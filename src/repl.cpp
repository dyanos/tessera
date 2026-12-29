#include "compiler_session.h"
#include "repl.h"
#include "script_full.h"
#include "NativeRuntime.h"
#include "repl_input.h"
#include "lexer.h"
#include "script_members.h"
#include "parser.h"
#include "ProgramNode.h"
#include "FunctionDeclarationNode.h"
#include "VariableDeclarationNode.h"
#include "type_checker.h"
#include "macro_hygiene.h"
#include "macro_expander.h"
#include "default_arguments.h"
#include "sugar.h"
#include "enums.h"
#include "interfaces.h"
#include "LambdaExpressionNode.h"
#include "verifier.h"
#include "codegen.h"
#include "llvm_compat.h"
#include <llvm/ExecutionEngine/ExecutionEngine.h>
#include <llvm/ExecutionEngine/MCJIT.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Target/TargetMachine.h>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <unordered_set>
#include <llvm/Support/DynamicLibrary.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace {
const char* scriptType(char kind) {
    switch (kind) {
        case 'i': return "Int";
        case 'o': return "Long";
        case 'f': return "Float";
        case 'd': return "Double";
        case 'b': return "Boolean";
        case 's': return "String";
        case 'v': return "Unit";
        default: throw std::invalid_argument("Invalid host signature");
    }
}

void emitTypedCallback(llvm::Function& fn, void* dispatch, void* context) {
    auto& ctx = fn.getContext();
    llvm::IRBuilder<> b(llvm::BasicBlock::Create(ctx, "entry", &fn));
    auto* ptr = llvm::PointerType::getUnqual(ctx);
    auto* word = b.getInt64Ty();
    auto address = [&](void* value) {
        return llvm::ConstantExpr::getIntToPtr(b.getInt64(reinterpret_cast<uintptr_t>(value)), ptr);
    };
    auto* result = b.CreateAlloca(word);
    b.CreateStore(b.getInt64(0), result);
    auto* args = b.CreateAlloca(word, b.getInt64(fn.arg_size() + 1));
    for (auto& arg : fn.args()) {
        llvm::Value* value = &arg;
        auto* type = arg.getType();
        if (type->isPointerTy()) value = b.CreatePtrToInt(value, word);
        if (type->isFloatTy()) value = b.CreateBitCast(value, b.getInt32Ty());
        if (type->isDoubleTy()) value = b.CreateBitCast(value, word);
        b.CreateStore(b.CreateZExtOrTrunc(value, word), b.CreateGEP(word, args, b.getInt64(arg.getArgNo())));
    }
    auto* call = llvm::FunctionType::get(b.getVoidTy(), {ptr, ptr, ptr}, false);
    b.CreateCall(call, address(dispatch), {address(context), args, result});
    auto* type = fn.getReturnType();
    if (type->isVoidTy()) {
        b.CreateRetVoid();
        return;
    }
    auto* bits = b.CreateLoad(word, result);
    if (type->isPointerTy()) b.CreateRet(b.CreateIntToPtr(bits, ptr));
    else if (type->isFloatTy()) b.CreateRet(b.CreateBitCast(b.CreateTrunc(bits, b.getInt32Ty()), type));
    else if (type->isDoubleTy()) b.CreateRet(b.CreateBitCast(bits, type));
    else b.CreateRet(b.CreateTruncOrBitCast(bits, type));
}

struct Cell {
    std::unique_ptr<CodeGenerator> generator;
    std::unique_ptr<llvm::ExecutionEngine> engine;
};

struct Session {
    std::vector<Cell> cells;
    std::map<std::string, void*> addresses;
    std::map<std::string, void*> contexts;
    std::map<std::string, std::string> signatures;
    ProgramNode declarations;
    std::vector<void**> strings;

    void reset() {
        for (auto slot : strings) csec_rc_release(*slot);
        strings.clear();
        declarations.statements.clear();
        addresses.clear();
        contexts.clear();
        signatures.clear();
        cells.clear();
    }

    ~Session() { reset(); }

    bool evaluate(const std::string& source, llvm::TargetMachine& target,
                  const std::function<void*(const std::string&)>& resolve,
                  tess_script::Value* result = nullptr, std::string* diagnostic = nullptr, bool requireInt = false,
                  const std::string& binding = {}) {
        auto fail = [&](const std::string& reason) {
            if (diagnostic) *diagnostic = reason;
            else std::cerr << reason << '\n';
            return false;
        };
        auto& parent = tessera::currentSession();
        tessera::CompilerSession compilation;
        compilation.strictOwnership = parent.strictOwnership;
        compilation.deferredLambda = parent.deferredLambda;
        auto tokens = Lexer(source).tokenize();
        if (!signatures.empty())
            tess_script::lowerMembers(tokens, [&](const std::string& name) { return signatures.count(name) != 0; });
        for (const auto& token : tokens) {
            if (token.type == TokenType::UNKNOWN) {
                return fail("Unknown token at line " + std::to_string(token.line) + ", column " + std::to_string(token.column));
            }
        }
        Parser parser(tokens);
        std::unique_ptr<ASTNode> tree;
        if (result) {
            auto expression = std::make_unique<ProgramNode>();
            expression->statements.push_back(std::make_unique<VariableDeclarationNode>(
                "__tess.result", nullptr, parser.parseGeneratedExpression()));
            tree = std::move(expression);
        } else {
            tree = parser.parse(!diagnostic);
        }
        auto& program = dynamic_cast<ProgramNode&>(*tree);
        ProgramNode combined(declarations);
        size_t previous = combined.statements.size();
        for (auto& node : program.statements) combined.statements.push_back(std::move(node));
        program.statements.clear();
        ProgramNode saved;
        std::unordered_set<std::string> names;
        for (const auto& node : declarations.statements) {
            if (auto* var = dynamic_cast<VariableDeclarationNode*>(node.get())) names.insert(var->name);
        }
        for (size_t i = previous; i < combined.statements.size(); ++i) {
            auto& node = combined.statements[i];
            if (auto* var = dynamic_cast<VariableDeclarationNode*>(node.get())) {
                if (var->name == "main" || !names.insert(var->name).second) {
                    return fail("REPL binding already defined: " + var->name);
                }
            }
            if (dynamic_cast<FunctionDeclarationNode*>(node.get()) || dynamic_cast<VariableDeclarationNode*>(node.get())) {
                saved.statements.push_back(node->clone());
            }
        }
        if (!macros::resolveHygiene(&combined) || !lowerSugar(&combined) || !checkDefaultParameters(&combined) ||
            !lowerEnums(&combined) || !lowerInterfaces(&combined) || !markEscapingLambdas(&combined)) return false;

        auto& cg = compilation.codegen();
        cg.repl = true;
        csec_llvm::setTargetTriple(*cg.module, target.getTargetTriple());
        cg.module->setDataLayout(target.createDataLayout());
        TypeChecker checker;
        combined.accept(checker);
        if (checker.hasErrors()) return fail("Type checking failed (" + std::to_string(checker.getErrorCount()) + " errors)");
        char resultKind = 0;
        if (result) {
            auto* value = dynamic_cast<VariableDeclarationNode*>(combined.statements.back().get());
            if (value && value->type) {
                for (char kind : std::string("ifdbsvo"))
                    if (value->type->getName() == scriptType(kind)) resultKind = kind;
                if (value->type->isVoidTy()) resultKind = 'v';
            }
            if (requireInt && resultKind != 'i') return fail("Expected an Int expression");
            if (!resultKind) return fail("Unsupported script result type");
        }
        stripSpecifications(&combined);
        cg.generatingCode = true;
        auto& entry = cg.mainFunction->getEntryBlock();
        entry.getTerminator()->eraseFromParent();
        cg.builder.SetInsertPoint(&entry);
        std::vector<std::string> exports;
        std::vector<std::string> stringNames;
        for (const auto& item : signatures)
            if (item.second.front() == 's') cg.markStringFunction(item.first, true);
        for (size_t i = 0; i < combined.statements.size(); ++i) {
            auto* node = combined.statements[i].get();
            if (resultKind == 'v' && i == previous) {
                program.statements.push_back(std::move(combined.statements[i]));
                continue;
            }
            if (auto* var = dynamic_cast<VariableDeclarationNode*>(node)) {
                auto* type = var->type ? cg.getLLVMType(var->type.get()) : nullptr;
                if (!type || !(type->isIntegerTy() || type->isFloatingPointTy() || var->type->getName() == "String") ||
                    !var->initializer || var->isConstexpr) {
                    std::cerr << "REPL bindings require initialized scalar or String values\n";
                    return false;
                }
                if (i < previous) {
                    auto* global = new llvm::GlobalVariable(*cg.module, type, false,
                        llvm::GlobalValue::ExternalLinkage, nullptr, var->name);
                    auto* symbol = cg.symbolTable.lookup(var->name);
                    if (!symbol) return false;
                    symbol->value = global;
                } else {
                    exports.push_back(var->name);
                    if (var->type->getName() == "String") stringNames.push_back(var->name);
                }
            }
            if (i < previous) {
                if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(node)) {
                    if (fn->isExternal) fn->codegen();
                    else if (!fn->declarePrototype()) return false;
                }
            } else {
                program.statements.push_back(std::move(combined.statements[i]));
            }
        }
        if (!binding.empty() && cg.module->getNamedValue(binding))
            return fail("Host callback conflicts with an existing symbol: " + binding);
        std::vector<std::string> functions;
        for (auto& node : program.statements) {
            auto* fn = dynamic_cast<FunctionDeclarationNode*>(node.get());
            if (fn && !fn->isExternal) {
                auto* function = fn->declarePrototype();
                if (!function) return false;
                functions.push_back(function->getName().str());
            }
        }
        cg.enterCleanupScope();
        for (auto& node : program.statements) {
            if (dynamic_cast<FunctionDeclarationNode*>(node.get())) {
                llvm::IRBuilderBase::InsertPointGuard guard(cg.builder);
                node->codegen();
            } else {
                cg.enterTemporaryFrame();
                node->codegen();
                cg.exitTemporaryFrame();
            }
        }
        cg.emitCurrentScopeCleanups();
        cg.exitCleanupScope();
        cg.finalizeOwnershipFunctions();
        if (cg.errorCount) return false;
        if (!csec_llvm::terminatorOrNull(cg.builder.GetInsertBlock())) cg.builder.CreateRet(cg.builder.getInt32(0));
        cg.stripFreshTensorMarks();
        cg.elideConstantRefcounts();
        for (const auto& item : contexts) {
            auto* fn = cg.module->getFunction(item.first);
            if (!fn || fn->use_empty()) continue;
            if (signatures.count(item.first)) {
                emitTypedCallback(*fn, addresses.at(item.first), item.second);
                continue;
            }
            llvm::IRBuilder<> builder(llvm::BasicBlock::Create(cg.context, "entry", fn));
            auto* ptr = llvm::PointerType::getUnqual(cg.context);
            auto address = [&](void* value) {
                return llvm::ConstantExpr::getIntToPtr(builder.getInt64(reinterpret_cast<uintptr_t>(value)), ptr);
            };
            auto* type = llvm::FunctionType::get(builder.getInt32Ty(), {ptr, builder.getInt32Ty()}, false);
            builder.CreateRet(builder.CreateCall(type, address(addresses.at(item.first)), {address(item.second), fn->getArg(0)}));
        }
        if (llvm::verifyModule(*cg.module, &llvm::errs())) return false;
        std::vector<std::pair<llvm::GlobalValue*, void*>> mappings;
        for (auto& symbol : cg.module->global_values()) {
            if (!symbol.isDeclaration() || symbol.use_empty()) continue;
            auto name = symbol.getName().str();
            if (name.rfind("llvm.", 0) == 0) continue;
            auto found = addresses.find(name);
            void* ptr = found == addresses.end() ? resolve(name) : found->second;
            if (ptr) mappings.emplace_back(&symbol, ptr);
            else if (name != "malloc" && name != "free" && name != "printf" && name != "puts" &&
                     !llvm::sys::DynamicLibrary::SearchForAddressOfSymbol(name)) {
                return fail("Unresolved symbol: " + name);
            }
        }
        std::string error;
        llvm::EngineBuilder builder(std::move(cg.module));
        builder.setEngineKind(llvm::EngineKind::JIT).setErrorStr(&error);
        std::unique_ptr<llvm::ExecutionEngine> engine(builder.create());
        if (!engine) {
            return fail(error);
        }
        for (auto& item : mappings) engine->addGlobalMapping(item.first, item.second);
        auto start = engine->getFunctionAddress("main");
        if (!start || engine->hasError()) {
            return fail(engine->getErrorMessage());
        }
        std::map<std::string, void*> symbols;
        for (auto& name : exports) symbols[name] = reinterpret_cast<void*>(engine->getGlobalValueAddress(name));
        for (auto& name : functions) symbols[name] = reinterpret_cast<void*>(engine->getFunctionAddress(name));
        for (const auto& item : symbols) {
            if (!item.second || addresses.count(item.first)) {
                return fail("Cannot retain REPL binding " + item.first);
            }
        }
        reinterpret_cast<int(*)(int, char**)>(start)(0, nullptr);
        if (result) {
            void* slot = resultKind == 'v' ? nullptr : symbols.at("__tess.result");
            switch (resultKind) {
                case 'v': *result = std::monostate{}; break;
                case 'i': *result = *static_cast<int32_t*>(slot); break;
                case 'o': *result = *static_cast<int64_t*>(slot); break;
                case 'f': *result = *static_cast<float*>(slot); break;
                case 'd': *result = *static_cast<double*>(slot); break;
                case 'b': *result = *static_cast<uint8_t*>(slot) != 0; break;
                case 's': {
                    std::unique_ptr<char, decltype(&csec_rc_release)> text(*static_cast<char**>(slot), csec_rc_release);
                    *result = std::string(text ? text.get() : "");
                    break;
                }
            }
            return true;
        }
        if (!diagnostic) std::fflush(nullptr);
        cells.push_back({compilation.takeCodegen(), std::move(engine)});
        addresses.insert(symbols.begin(), symbols.end());
        for (const auto& name : stringNames) strings.push_back(static_cast<void**>(symbols.at(name)));
        for (auto& node : saved.statements) declarations.statements.push_back(std::move(node));
        return true;
    }
};
}

namespace tess_script {
namespace {
std::recursive_mutex& compilerMutex() {
    static std::recursive_mutex mutex;
    return mutex;
}

thread_local bool compiling = false;

struct Compilation {
    tessera::CompilerSession scope;
    Compilation() { compiling = true; }
    ~Compilation() { compiling = false; }
};

void* nativeSymbol(const std::string& name) {
#ifdef _WIN32
    auto module = GetModuleHandleW(L"System.Native.dll");
    return module ? reinterpret_cast<void*>(GetProcAddress(module, name.c_str())) : nullptr;
#elif defined(__APPLE__)
    if (auto* symbol = dlsym(RTLD_DEFAULT, name.c_str())) return symbol;
    return llvm::sys::DynamicLibrary::SearchForAddressOfSymbol(name);
#else
    return llvm::sys::DynamicLibrary::SearchForAddressOfSymbol(name);
#endif
}
}

struct FullSession::Impl {
    std::unique_ptr<llvm::TargetMachine> machine;
    Session session;

    bool run(const std::string& source, Value* result, std::string& error,
             void* callback = nullptr, bool contextual = false, void* context = nullptr,
             const std::string& signature = {}, bool requireInt = false) {
        std::lock_guard<std::recursive_mutex> lock(compilerMutex());
        if (compiling) {
            error = "Recursive FullSession execution is unsupported";
            return false;
        }
        Compilation compilation;
        error.clear();
        try {
            if (!machine) {
                LLVMLinkInMCJIT();
                llvm::InitializeNativeTarget();
                llvm::InitializeNativeTargetAsmPrinter();
                llvm::InitializeNativeTargetAsmParser();
                const llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
                const auto* target = csec_llvm::lookupTarget(triple, error);
                if (!target) return false;
                machine.reset(csec_llvm::createTargetMachine(*target, triple, "generic", "",
                    llvm::TargetOptions(), llvm::Reloc::PIC_));
                if (!machine) {
                    error = "Could not create a native JIT target";
                    return false;
                }
            }
            std::string declaration;
            if (callback) {
                const auto tokens = Lexer(source).tokenize();
                if (tokens.size() != 2 || tokens.front().type != TokenType::IDENTIFIER ||
                    tokens.front().value != source || source == "main" || session.addresses.count(source)) {
                    error = "Invalid or duplicate binding: " + source;
                    return false;
                }
                const std::string types = signature.empty() ? "ii" : signature;
                declaration = "external def " + source + "(";
                for (size_t i = 1; i < types.size(); ++i) {
                    if (i > 1) declaration += ", ";
                    declaration += "arg" + std::to_string(i) + ": " + scriptType(types[i]);
                }
                declaration += "): ";
                declaration += scriptType(types.front());
                declaration += ";";
            }
            if (!session.evaluate(callback ? declaration : source, *machine, nativeSymbol, result, &error,
                                  requireInt, callback ? source : std::string{})) {
                if (error.empty()) error = "Tessera compilation failed";
                return false;
            }
            if (callback) session.addresses.emplace(source, callback);
            if (contextual) session.contexts.emplace(source, context);
            if (!signature.empty()) session.signatures.emplace(source, signature);
            return true;
        } catch (const std::exception& exception) {
            error = exception.what();
            return false;
        }
    }
};

FullSession::FullSession() : impl(std::make_unique<Impl>()) {
    compilerMutex();
}

FullSession::~FullSession() {
    std::lock_guard<std::recursive_mutex> lock(compilerMutex());
    impl.reset();
}

bool FullSession::execute(const std::string& source, std::string& error) {
    return impl->run(source, nullptr, error);
}

bool FullSession::evaluate(const std::string& expression, int32_t& result, std::string& error) {
    Value value;
    if (!impl->run(expression, &value, error, nullptr, false, nullptr, {}, true)) return false;
    result = std::get<int32_t>(value);
    return true;
}

bool FullSession::evaluateTyped(const std::string& expression, Value& result, std::string& error) {
    return impl->run(expression, &result, error);
}

bool FullSession::bindTyped(const std::string& name, const std::string& signature, void* context,
                            void (*dispatch)(void*, const uint64_t*, uint64_t*), std::string& error) {
    if (!dispatch || signature.empty() || signature.find('v', 1) != std::string::npos) {
        error = "Invalid host callback";
        return false;
    }
    return impl->run(name, nullptr, error, reinterpret_cast<void*>(dispatch), true, context, signature);
}

bool FullSession::bind(const std::string& name, int32_t (*fn)(int32_t), std::string& error,
                       int32_t (*contextual)(void*, int32_t), void* context) {
    if (!fn && !contextual) {
        error = "Null host callback";
        return false;
    }
    return impl->run(name, nullptr, error, fn ? reinterpret_cast<void*>(fn) : reinterpret_cast<void*>(contextual),
                     contextual != nullptr, context);
}
}

int runRepl(llvm::TargetMachine& target, const std::function<void*(const std::string&)>& resolve) {
    Session session;
    std::vector<std::string> history;
    std::string cell;
    while (readReplCell(std::cin, std::cout, cell)) {
        if (cell == ":quit" || cell == ":exit" || cell == ":q") break;
        if (cell == ":reset") {
            session.reset();
            continue;
        }
        if (cell == ":history") {
            for (size_t i = 0; i < history.size(); ++i) std::cout << i + 1 << "  " << history[i] << '\n';
            continue;
        }
        if (cell == ":help") {
            std::cout << ":history  :reset  :quit  :help\n";
            continue;
        }
        if (!cell.empty() && cell.front() == ':') {
            std::cerr << "Unknown command: " << cell << '\n';
            continue;
        }
        try {
            auto source = prepareReplCell(cell);
            if (source.empty()) continue;
            history.push_back(cell);
            session.evaluate(source, target, resolve);
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
        }
    }
    return 0;
}
