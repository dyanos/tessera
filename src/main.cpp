// main.cpp
#include "source_map.h"
#include "absolute_memory.h"
#include "compiler_invocation.h"
#include "compiler_services.h"
#include "repl.h"
#include "verifier.h"
#include "dispatch.h"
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
#include "partial_types.h"
#include "macro_expander.h"
#include "macro_hygiene.h"
#include "macro_proc.h"
#include <llvm/Support/Program.h>
#include "hot_reload.h"
#include "hot_reload_ir.h"

#include <iostream>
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
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include "llvm_compat.h"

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

using namespace tessera::passes;
using tessera::OutputMode;

namespace {

void printUsage(const char* programName) {
    std::cerr
        << "Usage: " << programName << " [options] <input.t>\n"
        << "Options:\n"
        << "  --no-dispatch                Disable function specialization\n"
        << "  --experimental-dispatch      Enable scalar and target specialization\n"
        << "  --experimental-runtime-dispatch  Also allow a single cheap Int guard\n"
        << "  --trace-dispatch             Print dispatch decisions\n"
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
        << "  --static                     Embed the application runtime (shared libraries keep their own dependencies)\n"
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

void loadExternalLibraries(const std::vector<std::string>& libraries, const std::vector<std::string>& searchPaths) {
#if defined(_WIN32)
    const std::vector<std::pair<std::string, std::string>> forms = {{"", ""}, {"", ".dll"}};
#elif defined(__APPLE__)
    const std::vector<std::pair<std::string, std::string>> forms = {{"", ""}, {"lib", ".dylib"}, {"", ".dylib"}};
#else
    const std::vector<std::pair<std::string, std::string>> forms = {{"", ""}, {"lib", ".so"}, {"", ".so"}};
#endif
    for (const auto& library : libraries) {
        if (library.empty() || library == "System.Native" || library == "System.Compiler") continue;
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

int executeModule(
    std::unique_ptr<llvm::Module> module,
    const NativeRuntimeLibrary& runtime,
    llvm::EngineKind::Kind engineKind,
    const std::string& cpu,
    const std::string& features,
    const std::string& preferredEntry,
    std::vector<std::string> arguments,
    const char* driverEntry,
    bool hotReload = false) {
#ifdef _WIN32
    if ((module->getFunction("csec_set_command_line_args") || module->getFunction("csec_rc_release")) &&
        runtime.symbol("csec_alloc") && runtime.symbol("csec_free")) {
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
    llvm::sys::DynamicLibrary passes;
    if (auto* begin = module->getFunction("tess_pass_begin"); begin && begin->isDeclaration()) {
        const auto path = compilerPassLibrary(runtime);
        std::string error;
        passes = llvm::sys::DynamicLibrary::getPermanentLibrary(path.string().c_str(), &error);
        if (!passes.isValid()) {
            std::cerr << "Failed to load compiler passes '" << path.string() << "': " << error << '\n';
            return 1;
        }
    }
    for (llvm::Function& function : *module) {
        if (!function.isDeclaration() || function.isIntrinsic()) {
            continue;
        }
        const std::string name = function.getName().str();
        void* address = hotReload && name == hot_reload::dispatchSymbol
            ? reinterpret_cast<void*>(&hot_reload::Session::dispatch) : runtime.symbol(name);
        if (passes.isValid() && name.rfind("tess_pass_", 0) == 0) {
            address = passes.getAddressOfSymbol(name == "tess_pass_begin" ? driverEntry : name.c_str());
            if (!address) {
                std::cerr << "Missing compiler pass: " << name << '\n';
                return 1;
            }
        }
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
    std::unique_ptr<llvm::ExecutionEngine> engine(builder.create());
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
    auto hasWorkers = reinterpret_cast<int (*)()>(runtime.symbol("csec_threads_active"));
    if (hasWorkers && hasWorkers()) std::exit(exitCode);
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
    return executeModule(std::move(module), runtime, llvm::EngineKind::JIT, "", "", "", std::move(arguments),
                         "tess_pass_begin_ir");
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
    if (auto path = llvm::sys::findProgramByName(toolName)) return *path;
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
#ifndef _WIN32
            " -relocation-model=pic"
#endif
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
    return "lib" + library + ".so";
#endif
}

std::string systemLinkLibraryFileName(const std::string& library) {
    std::filesystem::path path(library);
    if (hasLibraryFileExtension(path)) {
        return path.filename().string();
    }
#ifdef _WIN32
    return library + ".lib";
#else
    return systemSharedLibraryFileName(library);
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
    static int executableAnchor = 0;
    const auto executable = utf8Path(llvm::sys::fs::getMainExecutable("", &executableAnchor));
    if (!executable.empty()) addDirectory(executable.parent_path());
    addDirectory(std::filesystem::path(outputPath).parent_path());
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

bool copyRuntimeLibrariesNextToOutput(
    const std::vector<std::filesystem::path>& runtimeLibraries,
    const std::string& outputPath) {
    const auto directory = std::filesystem::path(outputPath).parent_path();
    auto copy = [&](const std::filesystem::path& path) {
        const auto destination = directory / path.filename();
        std::error_code ec;
        if (std::filesystem::equivalent(path, destination, ec)) return true;
        if (std::filesystem::copy_file(path, destination, std::filesystem::copy_options::overwrite_existing, ec))
            return true;
        std::cerr << "Failed to copy '" << path.string() << "' to '" << destination.string()
                  << "': " << ec.message() << '\n';
        return false;
    };
    const auto runtime = systemSharedLibraryFileName("System.Native");
    const auto compiler = systemSharedLibraryFileName("System.Compiler");
    const bool hasRuntime = std::any_of(runtimeLibraries.begin(), runtimeLibraries.end(),
        [&](const auto& path) { return path.filename() == runtime; });
    for (const auto& library : runtimeLibraries) {
        if (!copy(library)) return false;
        if (library.filename() == compiler && !hasRuntime && !copy(library.parent_path() / runtime))
            return false;
#ifdef _WIN32
        if (library.filename() == compiler) {
            for (const char* name : {"System.Native.lib", "System.Compiler.lib"}) {
                if (!copy(library.parent_path() / name)) return false;
            }
        }
        if (library.filename() == compiler || library.filename() == runtime) {
            for (const char* name : {"zstd.dll", "libzstd.dll", "zlib.dll", "zlib1.dll", "libz3.dll"}) {
                if (library.filename() == runtime && std::string_view(name).find("zstd") == std::string_view::npos)
                    continue;
                std::error_code ec;
                const auto path = library.parent_path() / name;
                if (std::filesystem::is_regular_file(path, ec) && !copy(path)) return false;
            }
        }
#endif
    }
    return true;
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
    if (!importLibrary.empty() && (library == "System.Compiler" || library == "System.Native")) {
        runtimeLibraries.push_back(importLibrary.parent_path() / systemSharedLibraryFileName(library));
        return quoteCommandArg(importLibrary.string());
    }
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
    for (llvm::Function& function : module) {
        if (function.isDeclaration() || !function.hasExternalLinkage() || function.hasComdat() ||
            function.hasDLLExportStorageClass() || !function.getName().starts_with("_")) continue;
        function.setLinkage(llvm::GlobalValue::InternalLinkage);
    }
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
        if (staticRuntime && library == "System.Native") {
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
        if ((!staticRuntime || library != "System.Native") && startsWithSystemLibraryPrefix(library)) {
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

    if (!copyRuntimeLibrariesNextToOutput(runtimeLibrariesToCopy, outputPath)) return false;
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
            if (staticRuntime && library == "System.Native") {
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

    if (!copyRuntimeLibrariesNextToOutput(runtimeLibrariesToCopy, outputPath)) return false;
    std::cout << "Wrote executable: " << outputPath << (staticRuntime ? " (static runtime)" : "") << std::endl;
    return true;
#endif
}
}


namespace tessera {

Invocation::~Invocation() {
    if (ownsProcModules) macros::releaseProcModules();
}

int Invocation::options(int argc, char** argv, bool positional, const char* launcher) {
    dispatch::options() = {};
    program = argv[0];
    if (launcher) driverPrefix = {launcher, program, "--"};
    quiet = positional;
    tessmem::compilation = {};
    tessmem::compilation.binaryDirectory = utf8Path(llvm::sys::fs::getMainExecutable(argv[0], nullptr)).parent_path();
    expandedLineMap().clear();
    importErrors().clear();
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
    bool inputFileSet = false;
    bool repl = false;
    bool parsingRuntimeArgs = false;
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
        if (arg == "--no-dispatch") { dispatch::options().disabled = true; continue; }
        if (arg == "--trace-dispatch") { dispatch::options().trace = true; continue; }
        if (arg == "--experimental-dispatch" || arg == "--experimental-runtime-dispatch") {
            dispatch::options().experimental = true;
            if (arg == "--experimental-runtime-dispatch") dispatch::options().runtime = true;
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
        outputMode = OutputMode::Repl;
        return -1;
    }
    if (!quiet && outputMode != OutputMode::Run) {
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

    if (hotReload) {
        compilerOptions = driverPrefix;
        for (int i = 1; i < argc && std::string_view(argv[i]) != "--"; ++i) {
            compilerOptions.emplace_back(argv[i]);
        }
    }
    if (outputFile.empty() && (outputMode == OutputMode::EmitIR || outputMode == OutputMode::EmitObject ||
                               outputMode == OutputMode::EmitExecutable)) {
        outputFile = defaultOutputPath(inputFile, outputMode);
    }
    return -1;
}

int Invocation::interactive() {
    auto host = createHostTarget(marchNative);
    NativeRuntimeLibrary runtime;
    if (!host.machine || !loadNativeRuntime(program.c_str(), runtime)) return 1;
    llvm::InitializeNativeTargetAsmParser();
    loadExternalLibraries(linkLibraries, linkPaths);
    return runRepl(*host.machine, [&](const std::string& name) { return runtime.symbol(name); });
}

int Invocation::executeIR() {
    return runIRFile(inputFile, runtimeArgs, program.c_str());
}

int Invocation::readImports() {
    macros::registry().mainFile = std::filesystem::path(inputFile).filename().string();
    tessmem::compilation.enabled = !procMacroModule && !hotReload &&
        (outputMode == OutputMode::EmitIR || outputMode == OutputMode::EmitObject ||
         outputMode == OutputMode::EmitExecutable || outputMode == OutputMode::SyntaxOnly);
    code = expandImports(inputFile, hotReload ? &initialSnapshot : nullptr);
    if (!initialSnapshot.readable) {
        std::cerr << "hot reload: source is unavailable\n";
        return 1;
    }
    if (!checkInput(inputFile, code)) return 1;
    return 0;
}

int Invocation::combinePartials() {
    return mergePartials(code) ? 0 : 1;
}

int Invocation::addWrappers() {
    return addProcWrappers(code) ? 0 : 1;
}

int Invocation::loadMacros() {
    ownsProcModules = !macros::procModulePaths().empty();
    return prepareProcMacros(program.c_str(), inputFile, driverPrefix) ? 0 : 1;
}

int Invocation::lex() {
    Lexer lexer(code);
    tokens = lexer.tokenize();
    return checkTokens(tokens) ? 0 : 1;
}

int Invocation::parse() {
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
    if (!quiet && outputMode != OutputMode::Run && outputMode != OutputMode::Expand)
        std::cout << "Parsing completed successfully." << std::endl;
    return 0;
}

int Invocation::showExpansion() {
    std::cout << macros::formatExpanded(tokens);
    return 0;
}

int Invocation::hygiene() {
    return macros::resolveHygiene(ast.get()) ? 0 : 1;
}

int Invocation::sugar() {
    return lowerSugar(ast.get()) ? 0 : 1;
}

int Invocation::defaults() {
    return checkDefaultParameters(ast.get()) ? 0 : 1;
}

int Invocation::enums() {
    return lowerEnums(ast.get()) ? 0 : 1;
}

int Invocation::interfaces() {
    return lowerInterfaces(ast.get()) ? 0 : 1;
}

int Invocation::captures() {
    return markEscapingLambdas(ast.get()) ? 0 : 1;
}

int Invocation::target() {
    hostTarget = createHostTarget(marchNative);
    return configureTarget(hostTarget, ast.get(), memoryMap) ? 0 : 1;
}

int Invocation::types() {
    checker = std::make_unique<TypeChecker>();
    if (verifierOptions().framesEnabled()) checker->frameTargets = &bindings;
    if (!dispatch::prepare(ast.get(), hostTarget.features) || !checkTypes(ast.get(), *checker)) return 1;
    if (outputMode == OutputMode::Verify) return 0;
    if (dispatch::needsVerification()) return verify();
    return dispatch::finish() ? 0 : 1;
}

int Invocation::verify() {
    std::error_code canonicalError;
    auto mainFile = std::filesystem::weakly_canonical(std::filesystem::path(inputFile), canonicalError);
    const bool automatic = outputMode != OutputMode::Verify;
    const int status = verifyProgram(ast.get(), canonicalError ? inputFile : mainFile.string(), bindings, automatic);
    if (status && (!automatic || dispatch::mandatory())) return status;
    return dispatch::finish(status == 0) ? 0 : 1;
}

int Invocation::codegen() {
    stripSpecifications(ast.get());
    if (debugInfo) {
#ifdef _WIN32
        debuginfo::enable(inputFile, true);
#else
        debuginfo::enable(inputFile, false);
#endif
    }
    return generateIR(ast.get()) ? 0 : 1;
}

int Invocation::entry() {
    LLVMLinkInMCJIT();
    LLVMLinkInInterpreter();
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();

    auto& codeGen = CodeGenerator::getInstance();
    if (!finalizeEntry(codeGen, entryName)) return 1;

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
    return 0;
}

int Invocation::checkIR() {
    return verifyIR(CodeGenerator::getInstance()) ? 0 : 1;
}

int Invocation::optimize() {
    auto& codeGen = CodeGenerator::getInstance();
    // With -march=native every function carries the host CPU so llc/clang generate code for it.
    if (marchNative && hostTarget.machine) {
        for (auto& function : *codeGen.module) {
            if (function.isDeclaration()) continue;
            function.addFnAttr("target-cpu", hostTarget.cpu);
            if (!hostTarget.features.empty()) function.addFnAttr("target-features", hostTarget.features);
        }
    }

    const bool jitRun = outputMode == OutputMode::Run && hostTarget.machine != nullptr;
    const bool interpreterRun = outputMode == OutputMode::Run && !jitRun;
    optimizeIR(codeGen, hostTarget.machine.get(), optLevel, interpreterRun);
    return 0;
}

int Invocation::writeIR() {
    return writeIRToFile(*CodeGenerator::getInstance().module, outputFile, !quiet) ? 0 : 1;
}

int Invocation::writeObject() {
    return writeObjectToFile(*CodeGenerator::getInstance().module, outputFile) ? 0 : 1;
}

int Invocation::linkExecutable() {
    auto& codeGen = CodeGenerator::getInstance();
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

int Invocation::execute() {
    auto& codeGen = CodeGenerator::getInstance();
    const bool jitRun = hostTarget.machine != nullptr;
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
        const auto workingDirectory = std::filesystem::current_path();
        auto readSnapshot = [sourcePath = std::filesystem::absolute(utf8Path(inputFile)), workingDirectory]() {
            hot_reload::SourceSnapshot result;
            expandImports(sourcePath, &result, &workingDirectory);
            return result;
        };
        const auto compiler = utf8Path(llvm::sys::fs::getMainExecutable(program.c_str(), nullptr));
        if (!hotSession->start(parts->stableIR, std::move(initialSnapshot), std::move(readSnapshot),
                               compiler, std::move(compilerOptions), workingDirectory)) return 1;
    }

    NativeRuntimeLibrary runtime;
    if (!loadNativeRuntime(program.c_str(), runtime)) {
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
    auto active = CodeGenerator::takeInstance();
    return executeModule(std::move(active->module), runtime,
                         jitRun ? llvm::EngineKind::Either : llvm::EngineKind::Interpreter,
                         marchNative ? hostTarget.cpu : "", hostTarget.features, entryName, std::move(arguments),
                         "tess_pass_begin_source", hotReload);
}

}
