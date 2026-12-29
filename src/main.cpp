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
#include "lexer.h"
#include "parser.h"
#include "ast.h"
#include "codegen.h"
#include "compiler_output.h"
#include "type_checker.h"
#include "utils.h"
#include "NativeRuntime.h"
#include "partial_types.h"
#include "macro_expander.h"
#include "macro_hygiene.h"
#include "macro_proc.h"
#include "hot_reload.h"
#include "hot_reload_ir.h"

#include <iostream>
#include <chrono>
#include <algorithm>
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
#include <string>
#include <system_error>
#include <vector>

using namespace tessera::passes;

namespace {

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

}


namespace tessera {

Invocation::~Invocation() {
    if (debugInfo) debuginfo::reset();
    if (ownsProcModules) macros::releaseProcModules();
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
    auto combine = [](std::vector<std::string> values, const std::vector<std::string>& extra) {
        for (const auto& item : extra) {
            if (std::find(values.begin(), values.end(), item) == values.end()) values.push_back(item);
        }
        return values;
    };
    auto allLinkLibraries = combine(linkLibraries, codeGen.externalLinkLibraries);
    auto allLinkPaths = combine(linkPaths, codeGen.externalLinkPaths);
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
    if (debugInfo) debuginfo::reset();
    auto active = CodeGenerator::takeInstance();
    return executeModule(std::move(active->module), runtime,
                         jitRun ? llvm::EngineKind::Either : llvm::EngineKind::Interpreter,
                         marchNative ? hostTarget.cpu : "", hostTarget.features, entryName, std::move(arguments),
                         "tess_pass_begin_source", hotReload);
}

}
