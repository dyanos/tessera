#include "repl.h"
#include "NativeRuntime.h"
#include "repl_input.h"
#include "lexer.h"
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
#include <llvm/IR/Verifier.h>
#include <llvm/Target/TargetMachine.h>
#include <iostream>
#include <map>
#include <unordered_set>
#include <llvm/Support/DynamicLibrary.h>

namespace {
struct Cell {
    std::unique_ptr<CodeGenerator> generator;
    std::unique_ptr<llvm::ExecutionEngine> engine;
};

struct Session {
    std::vector<Cell> cells;
    std::map<std::string, void*> addresses;
    ProgramNode declarations;
    std::vector<void**> strings;

    void reset() {
        for (auto slot : strings) csec_rc_release(*slot);
        strings.clear();
        declarations.statements.clear();
        addresses.clear();
        cells.clear();
    }

    ~Session() { reset(); }

    bool evaluate(const std::string& source, llvm::TargetMachine& target,
                  const std::function<void*(const std::string&)>& resolve) {
        macros::registry().resetUserMacros();
        auto tokens = Lexer(source).tokenize();
        for (const auto& token : tokens) {
            if (token.type == TokenType::UNKNOWN) {
                std::cerr << "Unknown token at line " << token.line << ", column " << token.column << '\n';
                return false;
            }
        }
        Parser parser(tokens);
        auto tree = parser.parse(true);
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
                    std::cerr << "REPL binding already defined: " << var->name << '\n';
                    return false;
                }
            }
            if (dynamic_cast<FunctionDeclarationNode*>(node.get()) || dynamic_cast<VariableDeclarationNode*>(node.get())) {
                saved.statements.push_back(node->clone());
            }
        }
        if (!macros::resolveHygiene(&combined) || !lowerSugar(&combined) || !checkDefaultParameters(&combined) ||
            !lowerEnums(&combined) || !lowerInterfaces(&combined) || !markEscapingLambdas(&combined)) return false;

        auto& cg = CodeGenerator::getInstance();
        cg.repl = true;
        csec_llvm::setTargetTriple(*cg.module, target.getTargetTriple());
        cg.module->setDataLayout(target.createDataLayout());
        TypeChecker checker;
        combined.accept(checker);
        if (checker.hasErrors()) return false;
        stripSpecifications(&combined);
        cg.generatingCode = true;
        auto& entry = cg.mainFunction->getEntryBlock();
        entry.getTerminator()->eraseFromParent();
        cg.builder.SetInsertPoint(&entry);
        std::vector<std::string> exports;
        std::vector<std::string> stringNames;
        for (size_t i = 0; i < combined.statements.size(); ++i) {
            auto* node = combined.statements[i].get();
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
                std::cerr << "Unresolved symbol: " << name << '\n';
                return false;
            }
        }
        std::string error;
        llvm::EngineBuilder builder(std::move(cg.module));
        builder.setEngineKind(llvm::EngineKind::JIT).setErrorStr(&error);
        std::unique_ptr<llvm::ExecutionEngine> engine(builder.create());
        if (!engine) {
            std::cerr << error << '\n';
            return false;
        }
        for (auto& item : mappings) engine->addGlobalMapping(item.first, item.second);
        auto start = engine->getFunctionAddress("main");
        if (!start || engine->hasError()) {
            std::cerr << engine->getErrorMessage() << '\n';
            return false;
        }
        std::map<std::string, void*> symbols;
        for (auto& name : exports) symbols[name] = reinterpret_cast<void*>(engine->getGlobalValueAddress(name));
        for (auto& name : functions) symbols[name] = reinterpret_cast<void*>(engine->getFunctionAddress(name));
        for (const auto& item : symbols) {
            if (!item.second || addresses.count(item.first)) {
                std::cerr << "Cannot retain REPL binding " << item.first << '\n';
                return false;
            }
        }
        reinterpret_cast<int(*)(int, char**)>(start)(0, nullptr);
        std::fflush(nullptr);
        cells.push_back({CodeGenerator::takeInstance(), std::move(engine)});
        addresses.insert(symbols.begin(), symbols.end());
        for (const auto& name : stringNames) strings.push_back(static_cast<void**>(symbols.at(name)));
        for (auto& node : saved.statements) declarations.statements.push_back(std::move(node));
        return true;
    }
};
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
        CodeGenerator::takeInstance();
    }
    return 0;
}
