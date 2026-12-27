// main.cpp
#include "source_map.h"
#include "absolute_memory.h"
#include "compiler_driver.h"
#include "repl.h"
#include "verifier.h"
#include "default_arguments.h"
#include "sugar.h"
#include "enums.h"
#include "LambdaExpressionNode.h"
#include "interfaces.h"
#include "debug_info.h"
#ifdef _WIN32
#define _CRTDBG_MAP_ALLOC
#include <stdlib.h>
#include <crtdbg.h>
#include <direct.h>
#else
#include <unistd.h>
#endif

#include "lexer.h"
#include "parser.h"
#include "ast.h"
#include "codegen.h"
#include "mangling.h"
#include "type_checker.h"
#include "utils.h"
#include "NativeRuntime.h"
#include "import_alias.h"
#include "partial_types.h"
#include "macro_expander.h"
#include "macro_hygiene.h"
#include "macro_proc.h"
#include "macro_typed.h"
#include <llvm/Support/Program.h>
#include "hot_reload.h"
#include "hot_reload_ir.h"

#include <iostream>
#include <streambuf>
#include <chrono>
#include <llvm/Support/TargetSelect.h>
#include <llvm/ExecutionEngine/ExecutionEngine.h>
#include <llvm/ExecutionEngine/GenericValue.h>
#include <llvm/ExecutionEngine/Interpreter.h>
#include <llvm/ExecutionEngine/MCJIT.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Support/DynamicLibrary.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/Signals.h>
#include <llvm/Support/raw_ostream.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <llvm/IR/PassManager.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>
#include "llvm_compat.h"
#include <llvm/Transforms/Utils/Mem2Reg.h>

#include "ProgramNode.h"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// Declared in source_map.h (outside the anonymous namespace: the verifier and codegen use them).
std::vector<SourceLocation>& expandedLineMap() {
    static std::vector<SourceLocation> map;
    return map;
}

SourceLocation sourceLocationOf(int expandedLine) {
    const auto& map = expandedLineMap();
    if (expandedLine < 1 || static_cast<size_t>(expandedLine) > map.size()) return {};
    return map[static_cast<size_t>(expandedLine - 1)];
}

namespace {

class ErrorLineCounter : public std::streambuf {
public:
    explicit ErrorLineCounter(std::ostream& stream) : stream(stream), target(stream.rdbuf()) { stream.rdbuf(this); }
    ~ErrorLineCounter() override { stream.rdbuf(target); }
    int count() const { return errors; }

protected:
    int overflow(int c) override {
        if (c == traits_type::eof()) return traits_type::not_eof(c);
        track(static_cast<char>(c));
        return target->sputc(static_cast<char>(c));
    }
    std::streamsize xsputn(const char* text, std::streamsize size) override {
        for (std::streamsize i = 0; i < size; ++i) track(text[i]);
        return target->sputn(text, size);
    }
    int sync() override { return target->pubsync(); }

private:
    void track(char c) {
        if (c == '\n') {
            line.clear();
            counted = false;
            return;
        }
        if (counted || line.size() >= 16) return;
        line.push_back(c);
        if (line == "Error" || line == "Type error") {
            ++errors;
            counted = true;
        }
    }

    std::ostream& stream;
    std::streambuf* target;
    std::string line;
    bool counted = false;
    int errors = 0;
};

enum class OutputMode {
    Run,
    RunIR,
    SyntaxOnly,
    Expand,
    Verify,
    EmitIR,
    EmitObject,
    EmitExecutable
};

void printUsage(const char* programName) {
    std::cerr
        << "Usage: " << programName << " [options] <input.t>\n"
        << "Options:\n"
        << "  --verify            Prove requires/ensures/assert/invariant with Z3 (no code is generated)\n"
        << "  --frame-ir <file>   Export scalar frame obligations to a new F1 file\n"
        << "  --frame-checker <path>  Require independent framecheck validation with --verify-frame\n"
        << "  --frame-extended    With --verify-frame, check loops, flat fields and Int status returns\n"
        << "  --verify-frame      With --verify, preserve proven unchanged local Int arguments\n"
        << "  --audit-frame       With --verify, report possible writes to mutable arguments\n"
        << "  --verify-wrap       --verify with wrap-around (bit-vector) integers; overflow is not an error\n"
        << "  --verify-overflow   with --verify-wrap, still report possible integer overflow\n"
        << "  --verify-timeout <ms>  --verify with a per-check solver time limit (default 10000)\n"
        << "  --experimental-deferred-lambda  Allow deferred initialization of function-typed val bindings\n"
        << "  --syntax-only, --parse-only  Parse only, no code generation\n"
        << "  --expand                     Print the program after macro expansion\n"
        << "  --macro-depth=N              Nested macro expansion limit (default 128)\n"
        << "  --repl                       Start an interactive session\n"
        << "  --run                        Compile in memory (JIT) and run; exits with the program's status\n"
        << "  --hot-reload --hot-entry=<name>  Reload an Int -> Int function from a DLL while --run executes (Windows x64)\n"
        << "  --run-ir <file.ll>            Run an existing LLVM IR module (JIT)\n"
        << "  --emit-ir, -S                Write LLVM IR (.ll)\n"
        << "  --memory-map <path>          Authorize absolute memory regions for LLVM AOT\n"
        << "  --emit-obj, -c               Write native object code (.obj/.o)\n"
        << "  --emit-exe                   Write native executable (.exe) (default)\n"
        << "  --static                     Link the runtime into the .exe (no System.Native.dll needed)\n"
        << "  -o <path>                    Output path for --emit-ir/--emit-obj/--emit-exe\n"
        << "  -O0 / -O1 / -O2 / -O3 / -O   Optimization level (-O = -O2; default: mem2reg only)\n"
        << "  -g                           Emit debug information (source lines, function names)\n"
        << "  -march=native                Generate code for this machine's CPU (e.g. AVX2/AVX-512)\n"
        << "  --link-lib <name-or-path>    Link an additional native library/import library\n"
        << "  --lib-path <dir>             Add a standard-library root searched by import\n"
        << "  --link-path <path>           Add a native library search path\n"
        << "  --strict-ownership           Force M2 strict ownership on (default; move-check all non-copy types)\n"
        << "  --no-strict-ownership        Opt out of default strict ownership (box-only move-checking)\n"
        << "  --leak-check                 Track heap blocks; run with CSEC_LEAK_CHECK=1 to report unfreed blocks\n"
        << "  -- <args...>                 Pass arguments to a program run with --run\n"
        << "  --mangle <itanium|msvc> <signature>\n"
        << "                               Print a C++ ABI mangled name and exit\n";
}

std::string trimInputPath(std::string path) {
    const auto first = path.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return "";
    }
    const auto last = path.find_last_not_of(" \t\r\n");
    path = path.substr(first, last - first + 1);

    if (path.size() >= 2 && path.front() == '"' && path.back() == '"') {
        path = path.substr(1, path.size() - 2);
    }

    return path;
}

std::string promptForInputFile(const char* programName) {
    std::cout << "Input file path: ";

    std::string inputFile;
    if (!std::getline(std::cin, inputFile)) {
        std::cerr << "No input file provided." << std::endl;
        printUsage(programName);
        return "";
    }

    inputFile = trimInputPath(inputFile);
    if (inputFile.empty()) {
        std::cerr << "No input file provided." << std::endl;
        printUsage(programName);
    }

    return inputFile;
}

int printMangledName(const char* programName, const std::string& style, const std::string& signature) {
    try {
        if (style == "itanium") {
            std::cout << mangleItaniumSignature(signature) << std::endl;
            return 0;
        }
        if (style == "msvc") {
            std::cout << mangleMSVCSignature(signature) << std::endl;
            return 0;
        }
        std::cerr << "Unknown mangling style: " << style << std::endl;
    } catch (const std::exception& ex) {
        std::cerr << "Mangling failed: " << ex.what() << std::endl;
    }
    std::cerr << "Usage: " << programName << " --mangle <itanium|msvc> <signature>" << std::endl;
    return 1;
}

std::string defaultOutputPath(const std::string& inputFile, OutputMode mode) {
    std::filesystem::path path(inputFile);
    if (path.has_parent_path()) {
        path = path.parent_path() / path.stem();
    }
    else {
        path = path.stem();
    }

    if (mode == OutputMode::EmitIR) {
        path.replace_extension(".ll");
    }
    else if (mode == OutputMode::EmitObject) {
#ifdef _WIN32
        path.replace_extension(".obj");
#else
        path.replace_extension(".o");
#endif
    }
    else if (mode == OutputMode::EmitExecutable) {
#ifdef _WIN32
        path.replace_extension(".exe");
#else
        path.replace_extension("");
#endif
    }

    return path.string();
}

llvm::Value* coerceReturnToInt32(llvm::IRBuilder<>& builder, llvm::Value* value) {
    if (!value) {
        return builder.getInt32(0);
    }

    llvm::Type* sourceType = value->getType();
    llvm::Type* int32Type = builder.getInt32Ty();
    if (sourceType == int32Type) {
        return value;
    }
    if (sourceType->isIntegerTy()) {
        unsigned sourceBits = sourceType->getIntegerBitWidth();
        if (sourceBits < 32) {
            return builder.CreateSExt(value, int32Type, "main.ret.sext");
        }
        if (sourceBits > 32) {
            return builder.CreateTrunc(value, int32Type, "main.ret.trunc");
        }
    }
    if (sourceType->isFloatingPointTy()) {
        return builder.CreateFPToSI(value, int32Type, "main.ret.fptosi");
    }
    return builder.getInt32(0);
}

bool acceptsMainArguments(CodeGenerator& cg, llvm::Function* function) {
    for (auto* symbol : cg.symbolTable.functionOverloads("main")) {
        if (symbol->function != function) continue;
        auto* signature = dynamic_cast<FunctionType*>(symbol->type.get());
        if (!signature || signature->parameterTypes.size() != 1) return false;
        auto* array = dynamic_cast<GenericType*>(signature->parameterTypes.front().get());
        return array && (array->getName() == "Array" || array->getName() == "Vector") &&
               array->typeArguments.size() == 1 && array->typeArguments.front()->getName() == "String";
    }
    return false;
}

llvm::Value* buildMainArguments(CodeGenerator& cg) {
    auto& b = cg.builder;
    auto* entry = b.GetInsertBlock();
    auto* i32 = b.getInt32Ty();
    auto* ptr = b.getPtrTy();
    auto countFn = cg.module->getOrInsertFunction("csec_command_line_arg_count", llvm::FunctionType::get(i32, false));
    auto argFn = cg.module->getOrInsertFunction("csec_command_line_arg", llvm::FunctionType::get(ptr, {i32}, false));
    auto* argc = b.CreateCall(countFn);
    auto* count = b.CreateSelect(b.CreateICmpSGT(argc, b.getInt32(0)), b.CreateSub(argc, b.getInt32(1)), b.getInt32(0));
    auto* args = cg.allocateArray(ptr, count, CodeGenerator::ArrayStorage::Heap, "args");
    cg.trackArrayElements(args, count);
    auto* loop = llvm::BasicBlock::Create(cg.context, "args.loop", entry->getParent());
    auto* done = llvm::BasicBlock::Create(cg.context, "args.done", entry->getParent());
    b.CreateCondBr(b.CreateICmpEQ(count, b.getInt32(0)), done, loop);
    b.SetInsertPoint(loop);
    auto* index = b.CreatePHI(i32, 2);
    index->addIncoming(b.getInt32(0), entry);
    auto* next = b.CreateAdd(index, b.getInt32(1));
    auto* text = b.CreateCall(argFn, {next});
    b.CreateStore(text, b.CreateInBoundsGEP(ptr, args, index));
    index->addIncoming(next, loop);
    b.CreateCondBr(b.CreateICmpULT(next, count), loop, done);
    b.SetInsertPoint(done);
    return args;
}

llvm::Function* rebuildRuntimeMain(CodeGenerator& codeGen) {
    llvm::Function* userMain = codeGen.module->getFunction("_main");
    if (!userMain) return codeGen.mainFunction;
    if (!userMain->arg_empty() && !acceptsMainArguments(codeGen, userMain)) {
        codeGen.reportError("expected main() or main(args: Array[String])");
        return codeGen.mainFunction;
    }

    for (llvm::BasicBlock& block : *codeGen.mainFunction) {
        for (llvm::Instruction& inst : block) {
            for (llvm::User* user : inst.users()) {
                auto* userInst = llvm::dyn_cast<llvm::Instruction>(user);
                if (userInst && userInst->getFunction() != codeGen.mainFunction) {
                    codeGen.reportError("a top-level value is used inside function '" +
                                        userInst->getFunction()->getName().str() +
                                        "'; declare it inside main() or pass it as an argument");
                    return codeGen.mainFunction;
                }
            }
        }
    }
    codeGen.mainFunction->deleteBody();
    llvm::BasicBlock* entry = llvm::BasicBlock::Create(codeGen.context, "entry", codeGen.mainFunction);
    llvm::IRBuilder<> builder(entry);

    auto* i8PtrTy = llvm::PointerType::getUnqual(codeGen.context);
    auto* argvTy = llvm::PointerType::getUnqual(i8PtrTy->getContext());
    auto* setArgs = codeGen.module->getFunction("csec_set_command_line_args");
    if (!setArgs) {
        setArgs = llvm::Function::Create(
            llvm::FunctionType::get(builder.getVoidTy(), {builder.getInt32Ty(), argvTy}, false),
            llvm::Function::ExternalLinkage,
            "csec_set_command_line_args",
            codeGen.module.get());
    }
    codeGen.requireSystemNative();
    builder.CreateCall(setArgs, {codeGen.mainFunction->getArg(0), codeGen.mainFunction->getArg(1)});

    auto* jitFunction = llvm::Function::Create(
        llvm::FunctionType::get(builder.getInt32Ty(), false),
        llvm::Function::InternalLinkage,
        "__csec_jit_entry",
        codeGen.module.get());
    llvm::BasicBlock* jitEntry = llvm::BasicBlock::Create(codeGen.context, "entry", jitFunction);
    codeGen.builder.SetInsertPoint(jitEntry);
    codeGen.builder.SetCurrentDebugLocation(llvm::DebugLoc());
    std::vector<llvm::Value*> args;
    if (!userMain->arg_empty()) args.push_back(buildMainArguments(codeGen));
    llvm::IRBuilder<> jitBuilder(codeGen.builder.GetInsertBlock());
    auto* result = jitBuilder.CreateCall(userMain, args);
    jitBuilder.CreateRet(coerceReturnToInt32(jitBuilder, result));
    builder.CreateRet(builder.CreateCall(jitFunction));
    return jitFunction;
}

std::filesystem::path utf8Path(const std::string& utf8);

struct NativeRuntimeLibrary {
    std::filesystem::path path;
    llvm::sys::DynamicLibrary library;
#ifdef _WIN32
    HMODULE module = nullptr;
#endif

    void* symbol(const std::string& name) const {
#ifdef _WIN32
        return reinterpret_cast<void*>(::GetProcAddress(module, name.c_str()));
#else
        return const_cast<llvm::sys::DynamicLibrary&>(library).getAddressOfSymbol(name.c_str());
#endif
    }
};

bool loadNativeRuntime(const char* programName, NativeRuntimeLibrary& runtime) {
    // The runtime sits next to the compiler (System.Native.dll, libSystem.Native.so, libSystem.Native.dylib).
    // Locate the compiler itself rather than trusting argv[0], which has no directory when run from PATH.
    static int mainExecutableAnchor = 0;
    std::filesystem::path executable = llvm::sys::fs::getMainExecutable(programName, &mainExecutableAnchor);
    if (executable.empty()) executable = std::filesystem::path(programName);
#if defined(_WIN32)
    const char* runtimeFileName = "System.Native.dll";
#elif defined(__APPLE__)
    const char* runtimeFileName = "libSystem.Native.dylib";
#else
    const char* runtimeFileName = "libSystem.Native.so";
#endif
    runtime.path = executable.parent_path() / runtimeFileName;
    std::string runtimeLoadError;
    runtime.library = llvm::sys::DynamicLibrary::getPermanentLibrary(runtime.path.string().c_str(), &runtimeLoadError);
    if (!runtime.library.isValid()) {
        std::cerr << "Failed to load native runtime '" << runtime.path.string()
                  << "': " << runtimeLoadError << std::endl;
        return false;
    }
#ifdef _WIN32
    runtime.module = ::LoadLibraryW(runtime.path.c_str());
    if (!runtime.module) {
        std::cerr << "Failed to get a Windows module handle for native runtime '"
                  << runtime.path.string() << "'." << std::endl;
        return false;
    }
#endif
    return true;
}

void loadExternalLibraries(const std::vector<std::string>& libraries, const std::vector<std::string>& searchPaths) {
#if defined(_WIN32)
    const std::vector<std::pair<std::string, std::string>> forms = {{"", ""}, {"", ".dll"}};
#elif defined(__APPLE__)
    const std::vector<std::pair<std::string, std::string>> forms = {{"", ""}, {"lib", ".dylib"}, {"", ".dylib"}};
#else
    const std::vector<std::pair<std::string, std::string>> forms = {{"", ""}, {"lib", ".so"}, {"", ".so"}};
#endif
    for (const auto& library : libraries) {
        if (library.empty() || library == "System.Native") continue;
        std::vector<std::filesystem::path> candidates;
        const std::filesystem::path given = utf8Path(library);
        for (const auto& [prefix, suffix] : forms) {
            const std::filesystem::path name = given.parent_path() / (prefix + given.filename().u8string() + suffix);
            for (const auto& directory : searchPaths) candidates.push_back(utf8Path(directory) / name);
            candidates.push_back(name);
        }
        for (const auto& candidate : candidates) {
            if (!llvm::sys::DynamicLibrary::LoadLibraryPermanently(candidate.string().c_str())) break;
        }
    }
}

std::filesystem::path resolveImportPath(const std::filesystem::path& includingFile, const std::string& target, const std::filesystem::path* workingDirectory);

bool prepareProcMacros(const char* programName, const std::string& inputFile) {
    auto& modules = macros::procModulePaths();
    if (modules.empty()) return true;
    static NativeRuntimeLibrary runtime;
    static bool runtimeLoaded = false;
    if (!runtimeLoaded) {
        if (!loadNativeRuntime(programName, runtime)) return false;
        runtimeLoaded = true;
    }
    static int anchor = 0;
    const std::string compiler = llvm::sys::fs::getMainExecutable(programName, &anchor);
    std::error_code ec;
    std::uintmax_t compilerSize = std::filesystem::file_size(compiler, ec);
    auto compilerTime = std::filesystem::last_write_time(compiler, ec).time_since_epoch().count();
    std::filesystem::path cacheDir;
    if (const char* env = std::getenv("CSEC_CACHE"); env && *env) cacheDir = std::filesystem::u8path(env);
    else cacheDir = std::filesystem::absolute(std::filesystem::u8path(inputFile), ec).parent_path() / ".tess-cache";
    std::filesystem::create_directories(cacheDir, ec);
    for (const std::string& module : modules) {
        const std::string text = read_utf8_file(module);
        try {
            if (macros::registerTypedModule(text)) continue;
        } catch (const macros::MacroError& e) {
            std::cerr << module << ":" << e.line << ":" << e.column << ": " << e.what() << std::endl;
            return false;
        }
        const std::string libText = read_utf8_file(resolveImportPath(std::filesystem::u8path(module), "std.macro", nullptr).string());
        std::ostringstream key;
        key << std::hex << std::hash<std::string>{}(module + "|" + text + "|" + libText + "|" +
                                                     std::to_string(compilerSize) + ":" +
                                                     std::to_string(static_cast<long long>(compilerTime)));
        const std::filesystem::path stem = std::filesystem::u8path(module).stem();
        const std::filesystem::path irPath = cacheDir / (stem.string() + "-" + key.str() + ".ll");
        if (!std::filesystem::is_regular_file(irPath, ec)) {
            const std::filesystem::path logPath = cacheDir / (stem.string() + "-" + key.str() + ".log");
            const std::string irString = irPath.string();
            const std::string logString = logPath.string();
            std::vector<llvm::StringRef> args = {compiler, "--proc-macro-module", "--emit-ir", "-o", irString, module};
            std::optional<llvm::StringRef> redirects[] = {std::nullopt, llvm::StringRef(logString), llvm::StringRef(logString)};
            std::string execError;
            int status = llvm::sys::ExecuteAndWait(compiler, args, std::nullopt, redirects, 0, 0, &execError);
            if (status != 0 || !std::filesystem::is_regular_file(irPath, ec)) {
                std::cerr << "Error: building macro module " << module << " failed";
                if (!execError.empty()) std::cerr << ": " << execError;
                std::cerr << std::endl << read_utf8_file(logString) << std::endl;
                std::filesystem::remove(irPath, ec);
                return false;
            }
            std::filesystem::remove(logPath, ec);
        }
        std::string error;
        if (!macros::loadProcModule(irPath.string(), [](const std::string& name) { return runtime.symbol(name); }, error)) {
            std::cerr << "Error: " << error << std::endl;
            return false;
        }
    }
    return true;
}

int executeModule(
    std::unique_ptr<llvm::Module> module,
    const NativeRuntimeLibrary& runtime,
    llvm::EngineKind::Kind engineKind,
    const std::string& cpu,
    const std::string& features,
    const std::string& preferredEntry,
    std::vector<std::string> arguments,
    bool hotReload = false) {
#ifdef _WIN32
    if (module->getFunction("csec_rc_release") && runtime.symbol("csec_alloc") && runtime.symbol("csec_free")) {
        auto bindAllocator = [&](const char* from, const char* to) {
            auto* declaration = module->getFunction(from);
            if (!declaration || !declaration->isDeclaration() || declaration->use_empty()) return;
            auto replacement = module->getOrInsertFunction(to, declaration->getFunctionType());
            declaration->replaceAllUsesWith(replacement.getCallee());
        };
        bindAllocator("malloc", "csec_alloc");
        bindAllocator("free", "csec_free");
    }
#endif
    // The host compiler emits numeric string-global identifiers (for example
    // @0). LLVM preserves those as unnamed GlobalValues, which the legacy
    // Interpreter backend rejects during module setup. Give them stable names
    // before handing the module to the execution engine.
    unsigned anonymousGlobalIndex = 0;
    for (llvm::GlobalVariable& global : module->globals()) {
        if (!global.hasName()) {
            global.setName("__csec_runir_global_" + std::to_string(anonymousGlobalIndex++));
        }
    }

    // The Interpreter does not reliably discover DLL exports through the
    // platform loader. Bind every external declaration that System.Native
    // exports before creating the execution engine.
    std::vector<std::pair<std::string, void*>> runtimeSymbols;
    for (llvm::Function& function : *module) {
        if (!function.isDeclaration() || function.isIntrinsic()) {
            continue;
        }
        const std::string name = function.getName().str();
        void* address = hotReload && name == hot_reload::dispatchSymbol
            ? reinterpret_cast<void*>(&hot_reload::Session::dispatch) : runtime.symbol(name);
        if (address) {
            llvm::sys::DynamicLibrary::AddSymbol(function.getName(), address);
            runtimeSymbols.emplace_back(name, address);
        }
    }

    if (llvm::Function* entry = module->getFunction(preferredEntry); entry && entry->hasLocalLinkage()) {
        entry->setLinkage(llvm::GlobalValue::ExternalLinkage);
    }

    std::string engineError;
    llvm::EngineBuilder builder(std::move(module));
    builder.setErrorStr(&engineError)
        .setEngineKind(engineKind)
        .setOptLevel(llvm::CodeGenOpt::getLevel(0).value());
    if (!cpu.empty()) {
        builder.setMCPU(cpu);
        llvm::SmallVector<llvm::StringRef, 32> attributes;
        llvm::StringRef(features).split(attributes, ',', -1, false);
        builder.setMAttrs(std::vector<std::string>(attributes.begin(), attributes.end()));
    }
    llvm::ExecutionEngine* engine = builder.create();
    if (!engine) {
        std::cerr << "Failed to create ExecutionEngine: " << engineError << std::endl;
        return 1;
    }

    for (const auto& [name, address] : runtimeSymbols) {
        if (llvm::GlobalValue* symbol = engine->FindFunctionNamed(name)) {
            engine->addGlobalMapping(symbol, address);
        }
    }

    llvm::Function* entryFunction = preferredEntry.empty() ? nullptr : engine->FindFunctionNamed(preferredEntry);
    if (!entryFunction) entryFunction = engine->FindFunctionNamed("main");
    if (!entryFunction) {
        // Host-emitted IR uses this zero-argument entrypoint instead of a C
        // ABI main function. It is still a valid executable CSEC program.
        entryFunction = engine->FindFunctionNamed("__csec_jit_entry");
    }
    if (!entryFunction) {
        std::cerr << "Input LLVM IR has no executable entry function." << std::endl;
        return 1;
    }

    // The program reads its arguments through the runtime (commandLineArg / csec_command_line_arg),
    // e.g. the self-hosted compiler's input and output paths: hand them to the loaded runtime.
    using SetCommandLineArgs = void (*)(int, char**);
    auto setCommandLineArgs = reinterpret_cast<SetCommandLineArgs>(runtime.symbol("csec_set_command_line_args"));
    if (!setCommandLineArgs) {
        std::cerr << "Native runtime does not export csec_set_command_line_args." << std::endl;
        return 1;
    }
    std::vector<char*> runtimeArgv;
    runtimeArgv.reserve(arguments.size());
    for (std::string& argument : arguments) {
        runtimeArgv.push_back(argument.data());
    }
    setCommandLineArgs(static_cast<int>(runtimeArgv.size()), runtimeArgv.data());

    const int exitCode = engine->runFunctionAsMain(entryFunction, arguments, {});
    std::fflush(nullptr);
    return exitCode;
}

int runIRFile(const std::string& inputFile, const std::vector<std::string>& runtimeArgs, const char* programName) {
    LLVMLinkInMCJIT();
    LLVMLinkInInterpreter();
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();

    NativeRuntimeLibrary runtime;
    if (!loadNativeRuntime(programName, runtime)) {
        return 1;
    }

    auto context = std::make_unique<llvm::LLVMContext>();
    llvm::SMDiagnostic diagnostic;
    auto module = llvm::parseIRFile(inputFile, diagnostic, *context);
    if (!module) {
        diagnostic.print(programName, llvm::errs());
        return 1;
    }
    if (llvm::verifyModule(*module, &llvm::errs())) {
        std::cerr << "Input LLVM IR is invalid." << std::endl;
        return 1;
    }

    std::vector<std::string> arguments;
    arguments.reserve(runtimeArgs.size() + 1);
    arguments.push_back(inputFile);
    arguments.insert(arguments.end(), runtimeArgs.begin(), runtimeArgs.end());
    return executeModule(std::move(module), runtime, llvm::EngineKind::JIT, "", "", "", std::move(arguments));
}

std::string trimAscii(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return "";
    }
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

bool startsWithImportKeyword(const std::string& text) {
    if (text.rfind("import", 0) != 0) {
        return false;
    }
    if (text.size() == 6) {
        return true;
    }
    char next = text[6];
    return next == ' ' || next == '\t' || next == '"' || next == '\'';
}

std::string parseImportTarget(const std::string& trimmedLine) {
    if (!startsWithImportKeyword(trimmedLine)) {
        return "";
    }

    // `import a.b.c`, `import "path.csec"`, optionally with an alias: `import a.b.c = name;`
    return csec_imports::splitImport(trimmedLine.substr(6)).target;
}

// Errors found while expanding imports (bad aliases); compilation stops after expansion if any.
std::vector<std::string>& importErrors() {
    static std::vector<std::string> errors;
    return errors;
}

// Build a path from a UTF-8 string. Constructing std::filesystem::path directly from a narrow
// std::string decodes it with the active code page on Windows, which hangs in the MSVC STL for
// some multi-byte sequences (e.g. Korean identifiers in an import path); u8path decodes UTF-8.
std::filesystem::path utf8Path(const std::string& utf8) {
    return std::filesystem::u8path(utf8);
}

std::filesystem::path resolveImportPath(
    const std::filesystem::path& includingFile,
    const std::string& target,
    const std::filesystem::path* workingDirectory = nullptr) {
    std::filesystem::path baseDir = includingFile.parent_path();
    // Interpret the import target as UTF-8. Constructing a path directly from a narrow std::string
    // routes through the active code page on Windows, which hangs in the MSVC STL for some
    // multi-byte (e.g. Korean) sequences; u8path decodes the bytes as UTF-8 instead.
    auto withExtensions = [](std::filesystem::path path) {
        if (path.has_extension()) return std::vector<std::filesystem::path>{path};
        std::vector<std::filesystem::path> paths;
        for (const char* extension : {".t", ".csec"}) {
            paths.push_back(std::filesystem::path(path).replace_extension(extension));
        }
        return paths;
    };
    std::error_code ec;
    const auto requestedPaths = withExtensions(utf8Path(target));
    if (requestedPaths.front().is_absolute()) {
        for (const auto& path : requestedPaths) {
            if (std::filesystem::is_regular_file(path, ec)) return path;
        }
        return requestedPaths.front();
    }

    std::vector<std::filesystem::path> candidates;
    const auto cwd = workingDirectory ? *workingDirectory : std::filesystem::current_path();
    for (const auto& root : {baseDir, cwd}) {
        for (const auto& path : requestedPaths) candidates.push_back(root / path);
    }

    if (target.find('.') != std::string::npos && target.find('/') == std::string::npos &&
        target.find('\\') == std::string::npos) {
        std::string dotted = target;
        for (char& ch : dotted) {
            if (ch == '.') {
                ch = static_cast<char>(std::filesystem::path::preferred_separator);
            }
        }
        const auto dottedPaths = withExtensions(utf8Path(dotted));
        for (const auto& root : {baseDir, cwd}) {
            for (const auto& path : dottedPaths) candidates.push_back(root / path);
        }
    }

    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate, ec) && std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    // Fall back to the standard library shipped with the compiler (shared with the self-host path).
    if (char* library = csec_find_library_module(target.c_str())) {
        std::string found = library;
        csec_free(library);
        if (!found.empty()) return utf8Path(found);
    }
    return candidates.front();
}

std::string expandImports(
    const std::filesystem::path& inputPath,
    std::vector<std::filesystem::path>& includeStack,
    std::vector<std::filesystem::path>& includedFiles,
    hot_reload::SourceSnapshot* snapshot = nullptr,
    const std::filesystem::path* workingDirectory = nullptr) {
    const bool quiet = workingDirectory != nullptr;
    std::error_code ec;
    auto canonicalPath = std::filesystem::weakly_canonical(inputPath, ec);
    if (ec) {
        canonicalPath = std::filesystem::absolute(inputPath, ec);
    }
    if (ec) {
        canonicalPath = inputPath;
    }

    for (const auto& active : includeStack) {
        if (active == canonicalPath) {
            if (snapshot) snapshot->readable = false;
            if (!quiet) std::cerr << "Import cycle detected at " << canonicalPath.string() << std::endl;
            return "";
        }
    }
    for (const auto& included : includedFiles) {
        if (included == canonicalPath) {
            return "";
        }
    }

    auto readSource = [snapshot](const std::filesystem::path& path) {
        if (!snapshot) return read_utf8_file(path.string());
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            snapshot->readable = false;
            return std::string{};
        }
        std::ostringstream bytes;
        bytes << file.rdbuf();
        if (file.bad()) snapshot->readable = false;
        std::string text = bytes.str();
        snapshot->recordFile(path, text);
        if (text.rfind("\xef\xbb\xbf", 0) == 0) text.erase(0, 3);
        return text;
    };
    std::string source = readSource(canonicalPath);
    if (source.empty() && (!std::filesystem::exists(canonicalPath, ec) ||
                           !std::filesystem::is_regular_file(canonicalPath, ec))) {
        if (!quiet) std::cerr << "Unable to read import: " << canonicalPath.string() << std::endl;
        return "";
    }
    if (source.rfind("#!", 0) == 0) {
        source.erase(0, source.find('\n') == std::string::npos ? source.size() : source.find('\n'));
    }

    // `import a.b = name;` makes `name.f` refer to the module's top-level function f in this file.
    {
        std::vector<std::string> errors;
        source = csec_imports::applyImportAliases(
            source,
            [&](const std::string& target) {
                const auto path = resolveImportPath(canonicalPath, target, workingDirectory);
                std::error_code existsEc;
                const bool exists = std::filesystem::is_regular_file(path, existsEc);
                if (snapshot) snapshot->recordImport(canonicalPath, target, path, exists);
                return exists ? path.string() : std::string();
            },
            [&](const std::string& path) { return readSource(utf8Path(path)); },
            errors, canonicalPath);
        if (!quiet) {
            for (const auto& error : errors) {
                importErrors().push_back(canonicalPath.string() + ": " + error);
            }
        }
    }

    includeStack.push_back(canonicalPath);
    includedFiles.push_back(canonicalPath);

    std::string output;
    size_t lineStart = 0;
    int lineNumber = 0;
    auto* lineMap = quiet ? nullptr : &expandedLineMap();
    while (lineStart < source.size()) {
        ++lineNumber;
        size_t lineEnd = source.find('\n', lineStart);
        bool hasNewline = lineEnd != std::string::npos;
        if (!hasNewline) {
            lineEnd = source.size();
        }

        std::string line = source.substr(lineStart, lineEnd - lineStart);
        const std::string trimmedLine = trimAscii(line);
        if (trimmedLine.rfind("import macro ", 0) == 0) {
            std::string target = csec_imports::splitImport(trimmedLine.substr(13)).target;
            const auto modulePath = resolveImportPath(canonicalPath, target, workingDirectory);
            std::error_code moduleEc;
            const bool foundModule = std::filesystem::is_regular_file(modulePath, moduleEc);
            if (snapshot) snapshot->recordImport(canonicalPath, target, modulePath, foundModule);
            if (!foundModule && !quiet) {
                importErrors().push_back(canonicalPath.string() + ": macro module '" + target + "' not found");
            }
            else if (!quiet) {
                const std::string resolved = std::filesystem::weakly_canonical(modulePath, moduleEc).string();
                auto& modules = macros::procModulePaths();
                if (std::find(modules.begin(), modules.end(), resolved) == modules.end()) modules.push_back(resolved);
            }
            if (lineMap) lineMap->push_back({canonicalPath.string(), lineNumber});
            if (hasNewline) output += '\n';
            if (!hasNewline) break;
            lineStart = lineEnd + 1;
            continue;
        }
        std::string target = parseImportTarget(trimmedLine);
        if (!target.empty()) {
            auto importPath = resolveImportPath(canonicalPath, target, workingDirectory);
            std::error_code importEc;
            const bool exists = std::filesystem::is_regular_file(importPath, importEc);
            if (target == "std.memory" && !quiet) {
                try {
                    if (!exists || !csec_imports::splitImport(trimmedLine.substr(6)).alias.empty())
                        throw std::runtime_error("expected direct import std.memory from the compiler library");
                    tessmem::compilation.loadModule(importPath, readSource(importPath));
                    tessmem::compilation.directImports.emplace(canonicalPath.string(), lineNumber);
                } catch (const std::exception& error) {
                    importErrors().push_back(canonicalPath.string() + ": " + error.what());
                }
                lineMap->push_back({canonicalPath.string(), lineNumber});
                output += line + "\n";
                if (!hasNewline) break;
                lineStart = lineEnd + 1;
                continue;
            }
            if (snapshot) snapshot->recordImport(canonicalPath, target, importPath, exists);
            if (exists) {
                const std::string imported = expandImports(importPath, includeStack, includedFiles, snapshot, workingDirectory);
                output += imported;
                // The "\n" closes the module's last line when it had no newline; otherwise it is an
                // empty line standing for this import line.
                if (lineMap && (imported.empty() || imported.back() == '\n')) {
                    lineMap->push_back({canonicalPath.string(), lineNumber});
                }
                output += "\n";
            }
            else {
                if (snapshot) snapshot->readable = false;
                // Unresolved imports stay in place (and are ignored); drop an alias the parser does not need.
                output += csec_imports::splitImport(trimAscii(line).substr(6)).alias.empty() ? line : "import " + target;
                if (lineMap) lineMap->push_back({canonicalPath.string(), lineNumber});
                if (hasNewline) {
                    output += "\n";
                }
            }
        }
        else {
            output += line;
            if (lineMap) lineMap->push_back({canonicalPath.string(), lineNumber});
            if (hasNewline) {
                output += "\n";
            }
        }

        if (!hasNewline) {
            break;
        }
        lineStart = lineEnd + 1;
    }

    includeStack.pop_back();
    return output;
}

std::string expandImports(const std::string& inputFile, hot_reload::SourceSnapshot* snapshot = nullptr) {
    std::vector<std::filesystem::path> includeStack;
    std::vector<std::filesystem::path> includedFiles;
    return expandImports(snapshot ? utf8Path(inputFile) : std::filesystem::path(inputFile),
                         includeStack, includedFiles, snapshot);
}

bool writeIRToFile(llvm::Module& module, const std::string& outputPath, bool announce = true) {
    std::error_code ec;
    llvm::raw_fd_ostream output(outputPath, ec, llvm::sys::fs::OF_Text);
    if (ec) {
        std::cerr << "Failed to open IR output file '" << outputPath << "': " << ec.message() << std::endl;
        return false;
    }

    module.print(output, nullptr);
    if (announce) {
        std::cout << "Wrote LLVM IR: " << outputPath << std::endl;
    }
    return true;
}

std::string quoteCommandArg(const std::string& value) {
    std::string quoted = "\"";
    for (char ch : value) {
        if (ch == '"') {
            quoted += "\\\"";
        }
        else {
            quoted += ch;
        }
    }
    quoted += "\"";
    return quoted;
}

std::string getEnvironmentVariable(const std::string& name) {
#ifdef _WIN32
    char* value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, name.c_str()) != 0 || !value) {
        return "";
    }
    std::string result(value);
    free(value);
    return result;
#else
    const char* value = std::getenv(name.c_str());
    return value ? std::string(value) : "";
#endif
}

std::filesystem::path findToolPath(const std::string& envVar, const std::string& fallbackName) {
    std::string envValue = getEnvironmentVariable(envVar);
    if (!envValue.empty()) {
        std::filesystem::path path(envValue);
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) {
            path /= fallbackName;
        }
        if (std::filesystem::exists(path, ec)) {
            auto canonicalPath = std::filesystem::weakly_canonical(path, ec);
            return ec ? path : canonicalPath;
        }
        return path;
    }
    return fallbackName;
}

std::filesystem::path findLlvmTool(const std::string& toolName) {
    std::string llvmBin = getEnvironmentVariable("LLVM_BIN");
    if (!llvmBin.empty()) {
        std::filesystem::path candidate = std::filesystem::path(llvmBin) / toolName;
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            auto canonicalPath = std::filesystem::weakly_canonical(candidate, ec);
            return ec ? candidate : canonicalPath;
        }
    }

    std::filesystem::path candidate = std::filesystem::absolute(
        std::filesystem::path("..") / "llvm-project" / "build" / "bin" / toolName);
    std::error_code ec;
    if (std::filesystem::exists(candidate, ec)) {
        auto canonicalPath = std::filesystem::weakly_canonical(candidate, ec);
        return ec ? candidate : canonicalPath;
    }
    return toolName;
}

std::filesystem::path findClangTool() {
#ifdef _WIN32
    std::filesystem::path fromLlvmBin = findLlvmTool("clang.exe");
#else
    std::filesystem::path fromLlvmBin = findLlvmTool("clang");
#endif
    std::error_code ec;
    if (std::filesystem::exists(fromLlvmBin, ec)) {
        auto canonicalPath = std::filesystem::weakly_canonical(fromLlvmBin, ec);
        return ec ? fromLlvmBin : canonicalPath;
    }

#ifdef _WIN32
    std::filesystem::path programFilesClang = R"(C:\Program Files\LLVM\bin\clang.exe)";
    if (std::filesystem::exists(programFilesClang, ec)) {
        auto canonicalPath = std::filesystem::weakly_canonical(programFilesClang, ec);
        return ec ? programFilesClang : canonicalPath;
    }
    return findToolPath("CLANG", "clang.exe");
#else
    return findToolPath("CLANG", "clang");
#endif
}

std::filesystem::path findNativeRuntimeSource() {
    std::vector<std::filesystem::path> candidates = {
        std::filesystem::path("src") / "NativeRuntime.cpp",
        std::filesystem::path("..") / "src" / "NativeRuntime.cpp",
        std::filesystem::path("..") / ".." / "src" / "NativeRuntime.cpp",
        std::filesystem::path("NativeRuntime.cpp")
    };
    std::error_code ec;
    for (const auto& candidate : candidates) {
        auto absolute = std::filesystem::absolute(candidate);
        if (std::filesystem::exists(absolute, ec)) {
            auto canonicalPath = std::filesystem::weakly_canonical(absolute, ec);
            return ec ? absolute : canonicalPath;
        }
    }
    return std::filesystem::absolute(std::filesystem::path("src") / "NativeRuntime.cpp");
}

bool writeObjectToFile(llvm::Module& module, const std::string& outputPath, bool announce = true) {
#ifdef _WIN32
    std::filesystem::path llcPath = findLlvmTool("llc.exe");
#else
    std::filesystem::path llcPath = findLlvmTool("llc");
#endif

    std::filesystem::path tempIR = std::filesystem::path(outputPath).replace_extension(".tmp.ll");
    if (!writeIRToFile(module, tempIR.string(), false)) {
        return false;
    }

    std::error_code ec;
    std::string command;
    if (std::filesystem::exists(llcPath, ec)) {
        command = quoteCommandArg(llcPath.string()) +
            " -filetype=obj -o " + quoteCommandArg(outputPath) + " " + quoteCommandArg(tempIR.string());
    }
    else {
        std::filesystem::path clangPath = findClangTool();
        command = quoteCommandArg(clangPath.string()) +
            " -Wno-override-module -c " + quoteCommandArg(tempIR.string()) +
            " -o " + quoteCommandArg(outputPath);
    }
#ifdef _WIN32
    command = "\"" + command + "\"";
#endif
    int result = std::system(command.c_str());
    std::error_code removeError;
    std::filesystem::remove(tempIR, removeError);
    if (result != 0) {
        std::cerr << "Failed to emit object file via LLVM toolchain. Command exited with code " << result << std::endl;
        return false;
    }

    if (announce) {
        std::cout << "Wrote object file: " << outputPath << std::endl;
    }
    return true;
}

bool startsWithSystemLibraryPrefix(const std::string& library) {
    return library.rfind("System.", 0) == 0;
}

bool hasLibraryFileExtension(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    return extension == ".lib" || extension == ".dll" || extension == ".so" ||
           extension == ".a" || extension == ".dylib" || extension == ".o" ||
           extension == ".obj";
}

std::string systemSharedLibraryFileName(const std::string& library) {
    std::filesystem::path path(library);
    if (hasLibraryFileExtension(path)) {
        return path.filename().string();
    }
#ifdef _WIN32
    return library + ".dll";
#elif defined(__APPLE__)
    return "lib" + library + ".dylib";
#else
    return library + ".so";
#endif
}

std::string systemLinkLibraryFileName(const std::string& library) {
    std::filesystem::path path(library);
    if (hasLibraryFileExtension(path)) {
        return path.filename().string();
    }
#ifdef _WIN32
    return library + ".lib";
#elif defined(__APPLE__)
    return "lib" + library + ".dylib";
#else
    return library + ".so";
#endif
}

std::vector<std::filesystem::path> systemLibrarySearchDirectories(
    const std::vector<std::string>& linkPaths,
    const std::string& outputPath) {
    std::vector<std::filesystem::path> directories;
    auto addDirectory = [&](std::filesystem::path path) {
        if (path.empty()) return;
        std::error_code ec;
        path = std::filesystem::absolute(path, ec);
        if (ec) return;
        for (const auto& existing : directories) {
            if (existing == path) return;
        }
        directories.push_back(path);
    };

    for (const auto& linkPath : linkPaths) {
        addDirectory(linkPath);
    }
    addDirectory(std::filesystem::path(outputPath).parent_path());
    // The runtime is built next to tess itself, so search there too: otherwise invoking
    // tess from another directory (without --link-path) cannot find it.
    {
        static int executableAnchor = 0;
        std::filesystem::path executable = llvm::sys::fs::getMainExecutable("", &executableAnchor);
        if (!executable.empty()) {
            addDirectory(executable.parent_path());
        }
    }
    addDirectory(std::filesystem::current_path());
    addDirectory(std::filesystem::current_path() / "Debug");
    addDirectory(std::filesystem::current_path() / "Release");
    addDirectory(std::filesystem::current_path() / "x64" / "Debug");
    addDirectory(std::filesystem::current_path() / "x64" / "Release");
    addDirectory(std::filesystem::current_path() / "build");
    addDirectory(std::filesystem::current_path() / "build-cmake-check");

    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::current_path(), ec)) {
        if (ec) {
            break;
        }
        if (!entry.is_directory(ec)) {
            continue;
        }
        const std::string name = entry.path().filename().string();
        if (name.rfind("build", 0) == 0) {
            addDirectory(entry.path() / "Debug");
            addDirectory(entry.path() / "Release");
        }
    }

    return directories;
}

std::filesystem::path findLibraryFile(
    const std::string& library,
    const std::string& fileName,
    const std::vector<std::filesystem::path>& directories) {
    std::filesystem::path libraryPath(library);
    std::error_code ec;
    if ((libraryPath.has_parent_path() || hasLibraryFileExtension(libraryPath)) &&
        std::filesystem::exists(libraryPath, ec)) {
        auto canonicalPath = std::filesystem::weakly_canonical(libraryPath, ec);
        return ec ? libraryPath : canonicalPath;
    }

    for (const auto& directory : directories) {
        std::filesystem::path candidate = directory / fileName;
        if (std::filesystem::exists(candidate, ec)) {
            auto canonicalPath = std::filesystem::weakly_canonical(candidate, ec);
            return ec ? candidate : canonicalPath;
        }
    }

    return {};
}

void copyRuntimeLibraryNextToOutput(
    const std::filesystem::path& runtimeLibrary,
    const std::string& outputPath) {
    if (runtimeLibrary.empty()) {
        return;
    }

    std::filesystem::path outputDirectory = std::filesystem::path(outputPath).parent_path();
    if (outputDirectory.empty()) {
        outputDirectory = std::filesystem::current_path();
    }
    std::error_code ec;
    std::filesystem::create_directories(outputDirectory, ec);
    std::filesystem::copy_file(
        runtimeLibrary,
        outputDirectory / runtimeLibrary.filename(),
        std::filesystem::copy_options::overwrite_existing,
        ec);
}

void copyRuntimeLibrariesNextToOutput(
    const std::vector<std::filesystem::path>& runtimeLibraries,
    const std::string& outputPath) {
    for (const auto& library : runtimeLibraries) {
        copyRuntimeLibraryNextToOutput(library, outputPath);
    }
}

std::string nativeLinkLibraryArg(const std::string& library) {
    if (library.empty()) {
        return "";
    }
    if (library.rfind("-l", 0) == 0 || library.rfind("-Wl,", 0) == 0) {
        return library;
    }

    std::filesystem::path path(library);
    const bool hasDirectory = path.has_parent_path();
    const std::string extension = path.extension().string();
    if (hasDirectory || extension == ".o") {
        return quoteCommandArg(library);
    }
    if (extension == ".so") {
        return "-l:" + path.filename().string();
    }
    if (extension == ".a") {
#ifdef __APPLE__
        std::string stemName = path.stem().string();
        if (stemName.rfind("lib", 0) == 0 && stemName.size() > 3) {
            return "-l" + stemName.substr(3);
        }
        return quoteCommandArg(library);
#else
        return "-l:" + path.filename().string();
#endif
    }
    if (extension == ".dylib") {
        std::string stem = path.stem().string();
        if (stem.rfind("lib", 0) == 0 && stem.size() > 3) {
            return "-l" + stem.substr(3);
        }
        return quoteCommandArg(library);
    }
    std::string stem = path.stem().string();
    if (path.filename().string().rfind("lib", 0) == 0 && stem.size() > 3) {
        return "-l" + stem.substr(3);
    }
    return "-l" + library;
}

std::string resolvedNativeLinkLibraryArg(
    const std::string& library,
    const std::vector<std::string>& linkPaths,
    const std::string& outputPath,
    std::vector<std::filesystem::path>& runtimeLibraries) {
    if (!startsWithSystemLibraryPrefix(library)) {
        return nativeLinkLibraryArg(library);
    }

    auto directories = systemLibrarySearchDirectories(linkPaths, outputPath);
    std::filesystem::path linkLibrary = findLibraryFile(library, systemLinkLibraryFileName(library), directories);
    std::filesystem::path sharedLibrary = findLibraryFile(library, systemSharedLibraryFileName(library), directories);
    if (!sharedLibrary.empty()) {
        runtimeLibraries.push_back(sharedLibrary);
    }
    if (!linkLibrary.empty()) {
        return quoteCommandArg(linkLibrary.string());
    }

#ifdef __APPLE__
    // Apple ld has no `-l:<file>` form; libSystem.Native.dylib is found via -lSystem.Native.
    {
        std::string stem = std::filesystem::path(systemLinkLibraryFileName(library)).stem().string();
        if (stem.rfind("lib", 0) == 0 && stem.size() > 3) stem = stem.substr(3);
        return "-l" + stem;
    }
#else
    return "-l:" + systemLinkLibraryFileName(library);
#endif
}

std::string resolvedWindowsLinkLibraryArg(
    const std::string& library,
    const std::vector<std::string>& linkPaths,
    const std::string& outputPath,
    std::vector<std::filesystem::path>& runtimeLibraries) {
    if (!startsWithSystemLibraryPrefix(library)) {
        return quoteCommandArg(library);
    }

    auto directories = systemLibrarySearchDirectories(linkPaths, outputPath);
    std::filesystem::path importLibrary = findLibraryFile(library, systemLinkLibraryFileName(library), directories);
    std::filesystem::path sharedLibrary = findLibraryFile(library, systemSharedLibraryFileName(library), directories);
    if (!sharedLibrary.empty()) {
        runtimeLibraries.push_back(sharedLibrary);
    }
    if (!importLibrary.empty()) {
        return quoteCommandArg(importLibrary.string());
    }
    return quoteCommandArg(systemLinkLibraryFileName(library));
}

std::filesystem::path findWindowsLinker() {
    std::filesystem::path linkerPath = "link.exe";
    if (std::filesystem::exists(linkerPath)) {
        return linkerPath;
    }

#ifdef _WIN32
    std::vector<std::filesystem::path> msvcRoots = {
        R"(C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC)",
        R"(C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC)"
    };
    std::error_code ec;
    for (const auto& msvcRoot : msvcRoots) {
        if (std::filesystem::exists(msvcRoot, ec)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(
                     msvcRoot, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (ec) {
                    break;
                }

                auto path = entry.path();
                std::string pathText = path.string();
                if (entry.is_regular_file(ec) && path.filename() == "link.exe" &&
                    pathText.find("\\bin\\Hostx64\\x64\\") != std::string::npos) {
                    auto canonicalPath = std::filesystem::weakly_canonical(path, ec);
                    return ec ? path : canonicalPath;
                }
            }
        }
    }
#endif

    return linkerPath;
}

#ifdef _WIN32
std::filesystem::path findMsvcX64LibPath(const std::filesystem::path& linkPath) {
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(linkPath, ec);
    const auto path = ec ? linkPath : canonical;
    const auto versionDir = path.parent_path().parent_path().parent_path().parent_path();
    auto libPath = versionDir / "lib" / "x64";
    if (std::filesystem::exists(libPath / "libcmt.lib", ec)) {
        return libPath;
    }
    return {};
}

std::filesystem::path findWindowsSdkLibRoot() {
    std::filesystem::path sdkLibRoot = R"(C:\Program Files (x86)\Windows Kits\10\Lib)";
    std::error_code ec;
    if (!std::filesystem::exists(sdkLibRoot, ec)) {
        return {};
    }

    std::filesystem::path best;
    for (const auto& entry : std::filesystem::directory_iterator(sdkLibRoot, ec)) {
        if (ec || !entry.is_directory(ec)) {
            continue;
        }
        auto candidate = entry.path();
        if (std::filesystem::exists(candidate / "ucrt" / "x64" / "ucrt.lib", ec) &&
            std::filesystem::exists(candidate / "um" / "x64" / "kernel32.lib", ec) &&
            (best.empty() || candidate.filename().string() > best.filename().string())) {
            best = candidate;
        }
    }
    return best;
}

std::filesystem::path findNativeRuntimeObject() {
    std::vector<std::filesystem::path> candidates = {
        std::filesystem::absolute(std::filesystem::path("csec++") / "x64" / "Debug" / "NativeRuntime.obj"),
        std::filesystem::absolute(std::filesystem::path("csec++") / "x64" / "Release" / "NativeRuntime.obj"),
        std::filesystem::absolute(std::filesystem::path("x64") / "Debug" / "NativeRuntime.obj"),
        std::filesystem::absolute(std::filesystem::path("x64") / "Release" / "NativeRuntime.obj"),
        std::filesystem::absolute(std::filesystem::path("Debug") / "NativeRuntime.obj"),
        std::filesystem::absolute(std::filesystem::path("Release") / "NativeRuntime.obj")
    };
    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

bool compileNativeRuntimeObject(const std::filesystem::path& linkPath, const std::filesystem::path& outputObject) {
    std::filesystem::path clPath = linkPath.parent_path() / "cl.exe";
    std::error_code ec;
    if (!std::filesystem::exists(clPath, ec)) {
        std::cerr << "MSVC compiler not found next to linker: " << clPath << std::endl;
        return false;
    }

    std::filesystem::path sourcePath = findNativeRuntimeSource();
    const auto versionDir = linkPath.parent_path().parent_path().parent_path().parent_path();
    const auto vcInclude = versionDir / "include";
    const auto sdkRoot = findWindowsSdkLibRoot();
    std::string command =
        quoteCommandArg(clPath.string()) +
        " /nologo /c /EHsc /std:c++17 /utf-8 /MT /O2 /DCSEC_NATIVE_STATIC /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS " +
        "/I" + quoteCommandArg(vcInclude.string()) + " ";
    if (!sdkRoot.empty()) {
        auto sdkBase = sdkRoot.parent_path().parent_path();
        command +=
            "/I" + quoteCommandArg((sdkBase / "Include" / sdkRoot.filename() / "ucrt").string()) + " " +
            "/I" + quoteCommandArg((sdkBase / "Include" / sdkRoot.filename() / "shared").string()) + " " +
            "/I" + quoteCommandArg((sdkBase / "Include" / sdkRoot.filename() / "um").string()) + " ";
    }
    command +=
        quoteCommandArg(sourcePath.string()) +
        " /Fo:" + quoteCommandArg(outputObject.string());
    command = "\"" + command + "\"";
    int result = std::system(command.c_str());
    if (result != 0) {
        std::cerr << "Failed to compile NativeRuntime.cpp. Command exited with code " << result << std::endl;
        return false;
    }
    return true;
}
#endif

bool writeExecutableToFile(
    llvm::Module& module,
    const std::string& outputPath,
    const std::vector<std::string>& linkLibraries,
    const std::vector<std::string>& linkPaths,
    bool staticRuntime) {
#ifndef _WIN32
    std::filesystem::path tempObject = std::filesystem::path(outputPath).replace_extension(".tmp.o");
    if (!writeObjectToFile(module, tempObject.string(), false)) {
        return false;
    }

    std::filesystem::path cxxPath = findToolPath("CXX", "c++");
    std::string cxx = cxxPath.string();
    std::vector<std::filesystem::path> runtimeLibrariesToCopy;

    // --static: compile the native runtime (NativeRuntime.cpp + its .inc units) straight into a temp
    // object and link it in, so the executable carries every csec_* symbol itself and does not depend
    // on a System.Native shared object at run time.
    std::filesystem::path staticRuntimeObject;
    if (staticRuntime) {
        staticRuntimeObject = std::filesystem::path(outputPath).replace_extension(".runtime.o");
        std::filesystem::path runtimeSource = findNativeRuntimeSource();
        std::string compileCommand =
            quoteCommandArg(cxx) + " -std=c++17 -O2 -DCSEC_NATIVE_STATIC -c " +
            quoteCommandArg(runtimeSource.string()) + " -o " + quoteCommandArg(staticRuntimeObject.string());
        if (std::system(compileCommand.c_str()) != 0) {
            std::cerr << "Failed to compile native runtime for --static from " << runtimeSource << std::endl;
            std::filesystem::remove(tempObject);
            return false;
        }
    }

    std::string linkCommand =
        quoteCommandArg(cxx) +
        " -o " + quoteCommandArg(outputPath) + " " +
        quoteCommandArg(tempObject.string());
    if (staticRuntime) {
        linkCommand += " " + quoteCommandArg(staticRuntimeObject.string());
    }
    for (const auto& linkPathArg : linkPaths) {
        if (!linkPathArg.empty()) {
            linkCommand += " -L" + quoteCommandArg(linkPathArg);
        }
    }
    for (const auto& library : linkLibraries) {
        // The runtime object already satisfies the System.* symbols under --static; skip its shared lib.
        if (staticRuntime && startsWithSystemLibraryPrefix(library)) {
            continue;
        }
        std::string linkArg = resolvedNativeLinkLibraryArg(library, linkPaths, outputPath, runtimeLibrariesToCopy);
        if (!linkArg.empty()) {
            linkCommand += " " + linkArg;
        }
    }
    linkCommand += " -pthread";
    bool linksSharedSystemLibrary = false;
    for (const auto& library : linkLibraries) {
        if (!staticRuntime && startsWithSystemLibraryPrefix(library)) {
            linksSharedSystemLibrary = true;
        }
    }
#ifdef __APPLE__
    // libSystem.Native.dylib's install name is @rpath/..., and it is copied next to the
    // executable, so the executable needs an LC_RPATH of @executable_path to load it.
    if (linksSharedSystemLibrary || !runtimeLibrariesToCopy.empty()) {
        linkCommand += " -Wl,-rpath,@executable_path";
    }
#else
    if (linksSharedSystemLibrary || !runtimeLibrariesToCopy.empty()) {
        linkCommand += " -Wl,-rpath,\\$ORIGIN";
    }
#endif
#ifndef __APPLE__
    linkCommand += " -ldl";
#endif

    int linkResult = std::system(linkCommand.c_str());
    std::error_code removeError;
    std::filesystem::remove(tempObject, removeError);
    if (!staticRuntimeObject.empty()) {
        std::filesystem::remove(staticRuntimeObject, removeError);
    }
    if (linkResult != 0) {
        std::cerr << "Failed to emit executable via native linker. Command exited with code " << linkResult << std::endl;
        return false;
    }

    copyRuntimeLibrariesNextToOutput(runtimeLibrariesToCopy, outputPath);
    std::cout << "Wrote executable: " << outputPath << (staticRuntime ? " (static runtime)" : "") << std::endl;
    return true;
#else
    std::filesystem::path tempObject = std::filesystem::path(outputPath).replace_extension(".tmp.obj");
    if (!writeObjectToFile(module, tempObject.string(), false)) {
        return false;
    }

    std::filesystem::path linkPath = findWindowsLinker();
    std::vector<std::filesystem::path> runtimeLibrariesToCopy;
    std::vector<std::string> linkArgs = {
        quoteCommandArg(linkPath.string()),
        "/NOLOGO",
        "/SUBSYSTEM:CONSOLE",
        "/STACK:16777216",
        "/OUT:" + quoteCommandArg(outputPath),
        quoteCommandArg(tempObject.string())
    };

    // --static: compile the native runtime (NativeRuntime.cpp + its .inc units) into a temp object with
    // CSEC_NATIVE_STATIC (plain, undecorated symbols) and link it straight in, so the executable carries
    // every csec_* symbol itself and needs no System.Native.dll beside it at run time.
    std::filesystem::path staticRuntimeObject;
    if (staticRuntime) {
        staticRuntimeObject = std::filesystem::path(outputPath).replace_extension(".runtime.obj");
        if (!compileNativeRuntimeObject(linkPath, staticRuntimeObject)) {
            std::cerr << "Failed to build native runtime object for --static." << std::endl;
            std::filesystem::remove(tempObject);
            return false;
        }
        linkArgs.push_back(quoteCommandArg(staticRuntimeObject.string()));
    }

    auto msvcLibPath = findMsvcX64LibPath(linkPath);
    if (!msvcLibPath.empty()) {
        linkArgs.push_back("/LIBPATH:" + quoteCommandArg(msvcLibPath.string()));
    }
    auto sdkLibRoot = findWindowsSdkLibRoot();
    if (!sdkLibRoot.empty()) {
        linkArgs.push_back("/LIBPATH:" + quoteCommandArg((sdkLibRoot / "ucrt" / "x64").string()));
        linkArgs.push_back("/LIBPATH:" + quoteCommandArg((sdkLibRoot / "um" / "x64").string()));
    }
    for (const auto& linkPathArg : linkPaths) {
        if (!linkPathArg.empty()) {
            linkArgs.push_back("/LIBPATH:" + quoteCommandArg(linkPathArg));
        }
    }
    if (debuginfo::enabled()) linkArgs.push_back("/DEBUG");
    linkArgs.push_back("libcmt.lib");
    linkArgs.push_back("libvcruntime.lib");
    linkArgs.push_back("libucrt.lib");
    linkArgs.push_back("kernel32.lib");
    linkArgs.push_back("ws2_32.lib");
    if (staticRuntime) linkArgs.push_back("winhttp.lib");
    linkArgs.push_back("legacy_stdio_definitions.lib");
    for (const auto& library : linkLibraries) {
        if (!library.empty()) {
            // The statically linked runtime object already satisfies the System.* symbols; skip its
            // import lib so no System.Native.dll dependency (or DLL copy) is introduced.
            if (staticRuntime && startsWithSystemLibraryPrefix(library)) {
                continue;
            }
            linkArgs.push_back(resolvedWindowsLinkLibraryArg(library, linkPaths, outputPath, runtimeLibrariesToCopy));
        }
    }

    std::string command;
    for (size_t i = 0; i < linkArgs.size(); ++i) {
        if (i > 0) {
            command += " ";
        }
        command += linkArgs[i];
    }
    command = "\"" + command + "\"";
    int result = std::system(command.c_str());
    std::error_code removeError;
    std::filesystem::remove(tempObject, removeError);
    if (!staticRuntimeObject.empty()) {
        std::filesystem::remove(staticRuntimeObject, removeError);
    }
    if (result != 0) {
        std::cerr << "Failed to emit executable via link.exe. Command exited with code " << result << std::endl;
        return false;
    }

    copyRuntimeLibrariesNextToOutput(runtimeLibrariesToCopy, outputPath);
    std::cout << "Wrote executable: " << outputPath << (staticRuntime ? " (static runtime)" : "") << std::endl;
    return true;
#endif
}
}

// The host target machine. The module gets its triple and data layout before code generation, so every
// size computed while generating code (allocation sizes, environment copies) matches the layout the
// object code uses, and the optimiser gets the target's cost model (needed, e.g., to vectorise loops).
// The CPU is the portable baseline ("generic": SSE2 on x86-64) unless -march=native asks for the host
// CPU and all of its features.
struct HostTarget {
    std::unique_ptr<llvm::TargetMachine> machine;
    std::string cpu;
    std::string features;
};

HostTarget createHostTarget(bool nativeCpu) {
    HostTarget host;
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    const llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
    std::string error;
    const llvm::Target* target = csec_llvm::lookupTarget(triple, error);
    if (!target) return host;
    host.cpu = "generic";
    if (nativeCpu) {
        host.cpu = llvm::sys::getHostCPUName().str();
        for (const auto& feature : csec_llvm::hostCPUFeatures()) {
            if (!host.features.empty()) host.features += ",";
            host.features += (feature.getValue() ? "+" : "-") + feature.getKey().str();
        }
    }
    llvm::TargetOptions options;
    host.machine.reset(csec_llvm::createTargetMachine(*target, triple, host.cpu, host.features, options, llvm::Reloc::PIC_));
    return host;
}

int tessCompilerMain(int argc, char** argv) {
    tessmem::compilation = {};
    tessmem::compilation.binaryDirectory = utf8Path(llvm::sys::fs::getMainExecutable(argv[0], nullptr)).parent_path();
    expandedLineMap().clear();
    std::string memoryMap;
#ifdef _WIN32
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
    // Report failed assertions and abort() on stderr instead of a modal dialog, which would block
    // test runs and scripts until someone clicks it.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    // CSEC_STACK_TRACE=1: print a symbolized stack trace on a crash or failed LLVM assertion (opt-in:
    // the handler makes a normal Debug-CRT exit report abort).
    if (const char* trace = std::getenv("CSEC_STACK_TRACE"); trace && *trace && *trace != '0') {
        llvm::sys::PrintStackTraceOnErrorSignal(argv[0]);
    }
    //_CrtSetBreakAlloc(3404);

    if (argc > 1 && std::string(argv[1]) == "--mangle") {
        if (argc < 4) {
            std::cerr << "Usage: " << argv[0] << " --mangle <itanium|msvc> <signature>" << std::endl;
            return 1;
        }
        return printMangledName(argv[0], argv[2], argv[3]);
    }

    /*if (argc < 2) {
        std::cout << "No input file provided." << std::endl;
        return -1;
    }

    // ?뚯씪??議댁옱?섎뒗吏 泥댄겕
    if (FILE* file = fopen(argv[1], "r")) {
        // ?꾨Т寃껊룄 ?섏? ?딅뒗??
    }
    else {
        std::cout << "File not found: " << argv[1] << std::endl;
        return -1;
    }*/

    OutputMode outputMode = OutputMode::EmitExecutable;
    std::string inputFile;
    bool inputFileSet = false;
    std::string outputFile;
    std::vector<std::string> linkLibraries;
    std::vector<std::string> linkPaths;
    std::vector<std::string> runtimeArgs;
    bool repl = false;
    bool parsingRuntimeArgs = false;
    // Optimization level: -1 = unspecified (legacy default: mem2reg only), 0 = -O0 (no passes),
    // 1/2/3 = -O1/-O2/-O3 (LLVM per-module default pipeline).
    int optLevel = -1;
    bool marchNative = false;
    bool debugInfo = false;
    // --static: link the native runtime directly into the emitted executable (no System.Native.dll
    // dependency at run time). Only affects --emit-exe.
    bool staticRuntime = false;
    bool leakCheck = false;
    bool procMacroModule = false;
    bool hotReload = false;
    std::string hotEntry;
    std::filesystem::path hotBuild;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (parsingRuntimeArgs) {
            runtimeArgs.push_back(std::move(arg));
            continue;
        }
        if (arg == "--") {
            parsingRuntimeArgs = true;
            continue;
        }
        if (arg == "--mangle") {
            if (i + 2 >= argc) {
                std::cerr << "Usage: " << argv[0] << " --mangle <itanium|msvc> <signature>" << std::endl;
                return 1;
            }
            std::string style = argv[++i];
            std::string signature = argv[++i];
            return printMangledName(argv[0], style, signature);
        }
        if (arg == "--repl") {
            repl = true;
            continue;
        }
        if (arg == "--experimental-deferred-lambda") {
            Parser::experimentalDeferredLambda = true;
            continue;
        }
        if (arg == "--syntax-only" || arg == "--parse-only") {
            outputMode = OutputMode::SyntaxOnly;
            continue;
        }
        if (arg == "--proc-macro-module") {
            procMacroModule = true;
            continue;
        }
        if (arg == "--expand") {
            outputMode = OutputMode::Expand;
            continue;
        }
        if (arg.rfind("--macro-depth=", 0) == 0) {
            macros::registry().depthLimit = std::max(1, std::atoi(arg.c_str() + 14));
            continue;
        }
        if (arg == "--verify") {
            // Type-check, then prove the contracts and assertions with Z3; no code is generated.
            outputMode = OutputMode::Verify;
            continue;
        }
        if (arg == "--frame-ir" || arg == "--frame-checker") {
            if (++i == argc || !*argv[i]) {
                std::cerr << "Missing path after " << arg << "\n";
                return 1;
            }
            (arg == "--frame-ir" ? verifierOptions().frameIR : verifierOptions().checker) = argv[i];
            continue;
        }
        if (arg == "--frame-extended") {
            verifierOptions().extended = true;
            continue;
        }
        if (arg == "--verify-frame") {
            verifierOptions().verifyFrame = true;
            continue;
        }
        if (arg == "--audit-frame") {
            verifierOptions().auditFrame = true;
            continue;
        }
        if (arg == "--verify-timeout") {
            // Per-check solver time limit in milliseconds (default 10000).
            if (i + 1 >= argc) {
                std::cerr << "Missing milliseconds after --verify-timeout" << std::endl;
                return 1;
            }
            outputMode = OutputMode::Verify;
            verifierOptions().timeoutMilliseconds = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
            continue;
        }
        if (arg == "--verify-wrap") {
            // Integers wrap around as in the compiled program (bit-vectors) instead of overflow being an error.
            outputMode = OutputMode::Verify;
            verifierOptions().wrapAround = true;
            continue;
        }
        if (arg == "--verify-overflow") {
            // With --verify-wrap: still report where arithmetic may overflow.
            outputMode = OutputMode::Verify;
            verifierOptions().reportOverflow = true;
            continue;
        }
        if (arg == "--strict-ownership") {
            // M2 strict ownership is on by default; kept for explicitness / forcing it back on.
            setStrictOwnership(true);
            continue;
        }
        if (arg == "--leak-check") {
            leakCheck = true;
            continue;
        }
        if (arg == "--no-strict-ownership") {
            // Opt out of default strict ownership for legacy/unmigrated code (e.g. the self-host
            // source): move-checking falls back to box-only.
            setStrictOwnership(false);
            continue;
        }
        if (arg == "--run") {
            outputMode = OutputMode::Run;
            continue;
        }
        if (arg == "--hot-reload") {
            hotReload = true;
            continue;
        }
        if (arg.rfind("--hot-entry=", 0) == 0) {
            hotEntry = arg.substr(12);
            if (hotEntry.empty()) {
                std::cerr << "hot reload: --hot-entry requires a function name\n";
                return 1;
            }
            continue;
        }
        if (arg.rfind("--hot-build=", 0) == 0 && arg.size() > 12) {
            hotBuild = utf8Path(arg.substr(12));
            continue;
        }
        if (arg == "--run-ir") {
            outputMode = OutputMode::RunIR;
            continue;
        }
        if (arg == "--emit-ir" || arg == "-S") {
            outputMode = OutputMode::EmitIR;
            continue;
        }
        if (arg == "--memory-map") {
            if (!memoryMap.empty() || ++i == argc || !*argv[i]) {
                std::cerr << "Expected a single --memory-map <path>\n";
                return 1;
            }
            memoryMap = argv[i];
            continue;
        }
        if (arg == "--emit-obj" || arg == "-c") {
            outputMode = OutputMode::EmitObject;
            continue;
        }
        if (arg == "--emit-exe") {
            outputMode = OutputMode::EmitExecutable;
            continue;
        }
        if (arg == "-g") { debugInfo = true; continue; }
        if (arg == "--static") {
            staticRuntime = true;
            continue;
        }
        if (arg == "-O0") { optLevel = 0; continue; }
        if (arg == "-O1") { optLevel = 1; continue; }
        if (arg == "-O2" || arg == "-O") { optLevel = 2; continue; }
        if (arg == "-O3") { optLevel = 3; continue; }
        if (arg == "-march=native") { marchNative = true; continue; }
        if (arg == "-o") {
            if (i + 1 >= argc) {
                std::cerr << "Missing output path after -o" << std::endl;
                printUsage(argv[0]);
                return 1;
            }
            outputFile = argv[++i];
            continue;
        }
        if (arg == "--lib-path") {
            if (i + 1 >= argc) {
                std::cerr << "Error: --lib-path requires a directory" << std::endl;
                return 1;
            }
            csec_add_library_root(argv[++i]);
            continue;
        }
        if (arg == "--link-lib") {
            if (i + 1 >= argc) {
                std::cerr << "Missing library after --link-lib" << std::endl;
                printUsage(argv[0]);
                return 1;
            }
            linkLibraries.push_back(argv[++i]);
            continue;
        }
        if (arg == "--link-path") {
            if (i + 1 >= argc) {
                std::cerr << "Missing path after --link-path" << std::endl;
                printUsage(argv[0]);
                return 1;
            }
            linkPaths.push_back(argv[++i]);
            continue;
        }
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        }
        if (!inputFileSet) {
            inputFile = arg;
            inputFileSet = true;
            continue;
        }
        std::cerr << "Unexpected argument: " << arg << std::endl;
        printUsage(argv[0]);
        return 1;
    }

    if ((!verifierOptions().frameIR.empty() && !verifierOptions().framesEnabled()) ||
        (!verifierOptions().checker.empty() && !verifierOptions().verifyFrame)) {
        std::cerr << "--frame-ir requires frame analysis and --frame-checker requires --verify-frame\n";
        return 1;
    }
    if (verifierOptions().extended && !verifierOptions().verifyFrame) {
        std::cerr << "--frame-extended requires --verify-frame\n";
        return 1;
    }
    if (verifierOptions().auditFrame && verifierOptions().verifyFrame) {
        std::cerr << "--audit-frame and --verify-frame are mutually exclusive\n";
        return 1;
    }
    if (verifierOptions().framesEnabled() && outputMode != OutputMode::Verify) {
        std::cerr << "Use --audit-frame or --verify-frame with --verify\n";
        return 1;
    }
    if (repl) {
        if (inputFileSet || outputMode != OutputMode::EmitExecutable || !outputFile.empty() || parsingRuntimeArgs ||
            hotReload || staticRuntime || debugInfo || optLevel >= 0 || procMacroModule || leakCheck) {
            std::cerr << "--repl requires an interactive session without a file or build options\n";
            return 1;
        }
        auto target = createHostTarget(marchNative);
        NativeRuntimeLibrary runtime;
        if (!target.machine || !loadNativeRuntime(argv[0], runtime)) return 1;
        llvm::InitializeNativeTargetAsmParser();
        loadExternalLibraries(linkLibraries, linkPaths);
        return runRepl(*target.machine, [&](const std::string& name) { return runtime.symbol(name); });
    }
    const bool scriptRun = outputMode == OutputMode::Run;
    if (!scriptRun) {
        char* cwd =
#ifdef _WIN32
            _getcwd(NULL, 0);
#else
            getcwd(NULL, 0);
#endif
        if (cwd) {
            std::cout << "get current directory: " << cwd << std::endl;
            free(cwd);
        }
        else {
            std::cout << "get current directory: <unavailable>" << std::endl;
        }
    }

    if (!inputFileSet) {
        inputFile = promptForInputFile(argv[0]);
        if (inputFile.empty()) {
            return 1;
        }
        inputFileSet = true;
    }

    if (hotReload || !hotEntry.empty() || !hotBuild.empty()) {
#if !defined(_WIN32) || !(defined(_M_X64) || defined(__x86_64__))
        std::cerr << "hot reload: Windows x64 is required\n";
        return 1;
#endif
        if (outputMode != OutputMode::Run || !hotReload || hotEntry.empty() || optLevel > 0 ||
            debugInfo || staticRuntime || !outputFile.empty()) {
            std::cerr << "hot reload: use --run --hot-reload --hot-entry=<name> with -O0 (the default)\n";
            return 1;
        }
        optLevel = 0;
    }

    if (outputMode == OutputMode::RunIR) {
        return runIRFile(inputFile, runtimeArgs, argv[0]);
    }

    macros::registry().mainFile = std::filesystem::path(inputFile).filename().string();
    tessmem::compilation.enabled = !procMacroModule && !hotReload &&
        (outputMode == OutputMode::EmitIR || outputMode == OutputMode::EmitObject ||
         outputMode == OutputMode::EmitExecutable || outputMode == OutputMode::SyntaxOnly);
    hot_reload::SourceSnapshot initialSnapshot;
    std::string code = expandImports(inputFile, hotReload ? &initialSnapshot : nullptr);
    if (!initialSnapshot.readable) {
        std::cerr << "hot reload: source is unavailable\n";
        return 1;
    }
    if (!importErrors().empty()) {
        for (const auto& error : importErrors()) {
            std::cerr << "Error: " << error << std::endl;
        }
        return 1;
    }
    if (code.empty()) {
        std::error_code ec;
        if (!std::filesystem::exists(inputFile, ec) || !std::filesystem::is_regular_file(inputFile, ec)) {
            std::cerr << "Unable to read input file: " << inputFile << std::endl;
            return 1;
        }
    }

    std::string partialError;
    if (!csec_imports::mergePartialTypes(code, partialError, &expandedLineMap())) {
        std::cerr << "Error: " << partialError << std::endl;
        return 1;
    }

    if (procMacroModule) {
        if (!macros::procModulePaths().empty()) {
            std::cerr << "Error: a macro module cannot use 'import macro'" << std::endl;
            return 1;
        }
        std::string wrappers;
        try {
            Lexer scanLexer(code);
            std::vector<Token> scanTokens = scanLexer.tokenize();
            Parser scanParser(scanTokens);
            auto scanned = scanParser.parse(true);
            std::string error;
            wrappers = macros::procWrapperSource(scanned.get(), error);
            if (!error.empty()) {
                std::cerr << "Error: " << error << std::endl;
                return 1;
            }
        }
        catch (const std::exception& e) {
            std::cerr << "Parsing failed: " << e.what() << std::endl;
            return 1;
        }
        macros::registry().resetUserMacros();
        code += '\n' + wrappers;
    }
    else if (!prepareProcMacros(argv[0], inputFile)) {
        return 1;
    }

    // 肄붾뱶 ?앹꽦
    Lexer lexer(code);
    std::vector<Token> tokens = lexer.tokenize();
    bool lexFailed = false;
    for (const auto& token : tokens) {
        if (token.type == TokenType::UNKNOWN) {
            std::cerr << "Lexing failed: unknown token '" << token.value
                      << "' at line " << token.line << ", column " << token.column << std::endl;
            lexFailed = true;
        }
    }
    if (lexFailed) return 1;

    std::unique_ptr<ASTNode> ast;
    const bool timed = outputMode == OutputMode::Verify && std::getenv("TESS_FRAME_TIMING");
    const auto parseStart = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    try {
        Parser parser(tokens);
        ast = parser.parse(true);
        if (timed) std::cerr << "parse_us=" << std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - parseStart).count() << std::endl;
    }
    catch (const std::exception& e) {
        std::cerr << "Parsing failed: " << e.what() << std::endl;
        return 1;
    }

    if (outputMode == OutputMode::Expand) {
        std::cout << macros::formatExpanded(tokens);
        return 0;
    }
    if (!scriptRun) std::cout << "Parsing completed successfully." << std::endl;
    if (!macros::resolveHygiene(ast.get()) || !lowerSugar(ast.get()) || !checkDefaultParameters(ast.get()) || !lowerEnums(ast.get()) || !lowerInterfaces(ast.get()) ||
        !markEscapingLambdas(ast.get())) {
        return 1;
    }
    if (outputMode == OutputMode::SyntaxOnly) {
        ast.reset();
        return 0;
    }

    //ASTPrinter printer;
    //ast->accept(printer);

    HostTarget hostTarget = createHostTarget(marchNative);
    if (hostTarget.machine) {
        auto& targetModule = *CodeGenerator::getInstance().module;
        csec_llvm::setTargetTriple(targetModule, hostTarget.machine->getTargetTriple());
        targetModule.setDataLayout(hostTarget.machine->createDataLayout());
    }

    if (tessmem::compilation.used || !memoryMap.empty()) {
        try {
            if (!hostTarget.machine || !tessmem::compilation.enabled)
                throw std::runtime_error("memory regions require an LLVM AOT target");
            tessmem::compilation.check(ast.get(), memoryMap, hostTarget.machine->getTargetTriple().str());
        } catch (const std::exception& error) {
            std::cerr << "Memory error: " << error.what() << '\n';
            return 1;
        }
    }
    TypeChecker typeChecker;
    frame::Bindings bindings;
    if (verifierOptions().framesEnabled()) typeChecker.frameTargets = &bindings;
    ast->accept(typeChecker);
    if (typeChecker.hasErrors()) {
        std::cerr << "Type checking found " << typeChecker.getErrorCount()
                  << " error(s). Aborting code generation." << std::endl;
        return 1;
    }
    if (outputMode == OutputMode::Verify) {
        std::error_code canonicalError;
        auto mainFile = std::filesystem::weakly_canonical(std::filesystem::path(inputFile), canonicalError);
        return verifyProgram(ast.get(), canonicalError ? inputFile : mainFile.string(), bindings);
    }
    stripSpecifications(ast.get());
    if (debugInfo) {
        // CodeView for the MSVC toolchain (Visual Studio, WinDbg), DWARF elsewhere.
#ifdef _WIN32
        debuginfo::enable(inputFile, true);
#else
        debuginfo::enable(inputFile, false);
#endif
    }
    CodeGenerator::getInstance().generatingCode = true;
    {
        ErrorLineCounter codegenErrors(std::cerr);
        ast->codegen();
        CodeGenerator::getInstance().errorCount = std::max(CodeGenerator::getInstance().errorCount, codegenErrors.count());
    }
    if (CodeGenerator::getInstance().errorCount > 0) {
        std::cerr << "Code generation found " << CodeGenerator::getInstance().errorCount
                  << " error(s)." << std::endl;
        return 1;
    }

    // Keep IR dumping opt-in; unconditional dumps make large template suites unreasonably slow.
    // CodeGenerator::getInstance().dumpIR();

    LLVMLinkInMCJIT();
    LLVMLinkInInterpreter();
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();

    auto& codeGen = CodeGenerator::getInstance();
    codeGen.finalizeOwnershipFunctions();
    llvm::Function* runtimeEntry = rebuildRuntimeMain(codeGen);
    const std::string entryName = runtimeEntry ? runtimeEntry->getName().str() : "";
    if (codeGen.errorCount > 0) {
        for (llvm::Function& function : *codeGen.module) {
            for (llvm::BasicBlock& block : function) block.dropAllReferences();
        }
        codeGen.module->dropAllReferences();
        return 1;
    }
    if (codeGen.mainFunction && !codeGen.mainFunction->empty()) {
        llvm::BasicBlock& rootEntry = codeGen.mainFunction->getEntryBlock();
        if (!csec_llvm::terminatorOrNull(&rootEntry)) {
            llvm::IRBuilder<> rootBuilder(&rootEntry);
            rootBuilder.CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(codeGen.context), 0));
        }
    }

    if (leakCheck) {
        auto* ptrTy = llvm::PointerType::getUnqual(codeGen.context);
        auto redirect = [&](const char* from, const char* to, llvm::FunctionType* type) {
            llvm::Function* original = codeGen.module->getFunction(from);
            if (!original || original->use_empty()) return;
            llvm::FunctionCallee tracked = codeGen.module->getOrInsertFunction(to, type);
            original->replaceAllUsesWith(tracked.getCallee());
        };
        redirect("malloc", "csec_alloc", llvm::FunctionType::get(ptrTy, { llvm::Type::getInt64Ty(codeGen.context) }, false));
        redirect("free", "csec_free", llvm::FunctionType::get(llvm::Type::getVoidTy(codeGen.context), { ptrTy }, false));
        codeGen.requireSystemNative();
    }
    codeGen.stripFreshTensorMarks();
    codeGen.elideConstantRefcounts();
    debuginfo::finalize();
    if (llvm::verifyModule(*codeGen.module, &llvm::errs())) {
        std::cerr << "Generated LLVM IR is invalid. Aborting execution." << std::endl;
        // Debug aid: CSEC_DUMP_INVALID_IR=<path> writes the rejected module for inspection.
        const std::string dumpPath = getEnvironmentVariable("CSEC_DUMP_INVALID_IR");
        if (!dumpPath.empty()) {
            std::error_code dumpError;
            llvm::raw_fd_ostream dump(dumpPath, dumpError, llvm::sys::fs::OF_Text);
            if (!dumpError) codeGen.module->print(dump, nullptr);
        }
        return 1;
    }

    // With -march=native every function carries the host CPU so llc/clang generate code for it.
    if (marchNative && hostTarget.machine) {
        for (auto& function : *codeGen.module) {
            if (function.isDeclaration()) continue;
            function.addFnAttr("target-cpu", hostTarget.cpu);
            if (!hostTarget.features.empty()) function.addFnAttr("target-features", hostTarget.features);
        }
    }

    llvm::PassBuilder PB(hostTarget.machine.get());
    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;

    PB.registerModuleAnalyses(MAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    // Choose the optimization pipeline by -O level. -O1/-O2/-O3 run LLVM's full per-module pipeline
    // (which already includes mem2reg, inlining, GVN, DCE, loop opts, ...). -O0 runs nothing. The
    // legacy default (no -O flag) promotes allocas to registers only.
    const bool jitRun = outputMode == OutputMode::Run && hostTarget.machine != nullptr;
    const bool interpreterRun = outputMode == OutputMode::Run && !jitRun;
    if (interpreterRun && optLevel >= 1) {
        std::cerr << "Note: no JIT target is available, so --run uses the LLVM interpreter without -O." << std::endl;
    }

    llvm::ModulePassManager MPM;
    if (!interpreterRun && optLevel >= 1) {
        llvm::OptimizationLevel level = llvm::OptimizationLevel::O2;
        if (optLevel == 1) level = llvm::OptimizationLevel::O1;
        else if (optLevel == 3) level = llvm::OptimizationLevel::O3;
        MPM = PB.buildPerModuleDefaultPipeline(level);
    }
    else if (interpreterRun || optLevel < 0) {
        llvm::FunctionPassManager FPM;
        FPM.addPass(llvm::PromotePass());
        MPM.addPass(llvm::createModuleToFunctionPassAdaptor(std::move(FPM)));
    }
    // optLevel == 0 with an emit mode: leave the module unoptimized.
    MPM.run(*codeGen.module, MAM);
    codeGen.elideConstantRefcounts();

    std::unique_ptr<hot_reload::Session> hotSession;
    if (hotReload) {
        if (!hostTarget.machine) {
            std::cerr << "hot reload: a native LLVM target is required\n";
            return 1;
        }
        std::string error;
        bool restartRequired = false;
        auto parts = hot_reload::partition(*codeGen.module, hotEntry, error, restartRequired);
        if (!parts) {
            const bool retryByRestart = !hotBuild.empty() && restartRequired;
            std::cerr << "hot reload: " << (retryByRestart ? "restart required: " : "") << error << '\n';
            return retryByRestart ? hot_reload::restartRequiredExit : 1;
        }
        auto linker = findWindowsLinker();
        if (!linker.is_absolute()) {
            if (auto found = llvm::sys::findProgramByName("link.exe")) linker = *found;
        }
        if (!linker.is_absolute() && !std::filesystem::exists(linker)) {
            std::cerr << "hot reload: link.exe was not found\n";
            return 1;
        }
        linker = std::filesystem::absolute(linker);
        if (!hotBuild.empty()) {
            return hot_reload::buildLibrary(*parts->library, *hostTarget.machine, linker, hotBuild,
                                            parts->stableIR, initialSnapshot) ? 0 : 1;
        }
        hotSession = std::make_unique<hot_reload::Session>();
        const auto directory = hotSession->initialDirectory();
        if (directory.empty() || !hot_reload::buildLibrary(*parts->library, *hostTarget.machine, linker, directory,
                                                          parts->stableIR, initialSnapshot)) return 1;
        std::vector<std::string> compilerOptions;
        for (int i = 1; i < argc && std::string_view(argv[i]) != "--"; ++i) {
            compilerOptions.emplace_back(argv[i]);
        }
        const auto workingDirectory = std::filesystem::current_path();
        auto readSnapshot = [sourcePath = std::filesystem::absolute(utf8Path(inputFile)), workingDirectory]() {
            std::vector<std::filesystem::path> includeStack;
            std::vector<std::filesystem::path> includedFiles;
            hot_reload::SourceSnapshot result;
            expandImports(sourcePath, includeStack, includedFiles, &result, &workingDirectory);
            return result;
        };
        const auto compiler = utf8Path(llvm::sys::fs::getMainExecutable(argv[0], nullptr));
        if (!hotSession->start(parts->stableIR, std::move(initialSnapshot), std::move(readSnapshot),
                               compiler, std::move(compilerOptions), workingDirectory)) return 1;
    }

    if (outputMode == OutputMode::EmitIR || outputMode == OutputMode::EmitObject ||
        outputMode == OutputMode::EmitExecutable) {
        if (outputFile.empty()) {
            outputFile = defaultOutputPath(inputFile, outputMode);
        }

        if (outputMode == OutputMode::EmitIR) {
            return writeIRToFile(*codeGen.module, outputFile) ? 0 : 1;
        }

        if (outputMode == OutputMode::EmitObject) {
            return writeObjectToFile(*codeGen.module, outputFile) ? 0 : 1;
        }

        std::vector<std::string> allLinkLibraries = linkLibraries;
        for (const auto& library : codeGen.externalLinkLibraries) {
            bool exists = false;
            for (const auto& current : allLinkLibraries) {
                if (current == library) {
                    exists = true;
                    break;
                }
            }
            if (!exists) allLinkLibraries.push_back(library);
        }
        std::vector<std::string> allLinkPaths = linkPaths;
        for (const auto& path : codeGen.externalLinkPaths) {
            bool exists = false;
            for (const auto& current : allLinkPaths) {
                if (current == path) {
                    exists = true;
                    break;
                }
            }
            if (!exists) allLinkPaths.push_back(path);
        }
        return writeExecutableToFile(*codeGen.module, outputFile, allLinkLibraries, allLinkPaths, staticRuntime) ? 0 : 1;
    }

    NativeRuntimeLibrary runtime;
    if (!loadNativeRuntime(argv[0], runtime)) {
        return 1;
    }
    std::vector<std::string> allLinkLibraries = linkLibraries;
    allLinkLibraries.insert(allLinkLibraries.end(), codeGen.externalLinkLibraries.begin(), codeGen.externalLinkLibraries.end());
    std::vector<std::string> allLinkPaths = linkPaths;
    allLinkPaths.insert(allLinkPaths.end(), codeGen.externalLinkPaths.begin(), codeGen.externalLinkPaths.end());
    loadExternalLibraries(allLinkLibraries, allLinkPaths);

    std::vector<std::string> arguments;
    arguments.reserve(runtimeArgs.size() + 1);
    arguments.push_back(inputFile);
    arguments.insert(arguments.end(), runtimeArgs.begin(), runtimeArgs.end());
    return executeModule(std::move(codeGen.module), runtime,
                         jitRun ? llvm::EngineKind::Either : llvm::EngineKind::Interpreter,
                         marchNative ? hostTarget.cpu : "", hostTarget.features, entryName, std::move(arguments), hotReload);
}



