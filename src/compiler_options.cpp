#include "compiler_invocation.h"
#include "absolute_memory.h"
#include "source_map.h"
#include "dispatch.h"
#include "macro_expander.h"
#include "mangling.h"
#include "parser.h"
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Signals.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string_view>
#ifdef _WIN32
#include <crtdbg.h>
#include <direct.h>
#else
#include <unistd.h>
#endif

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
        << "  --verify-stats      With --verify, report type checking, verification and solver statistics\n"
        << "  --experimental-verify-shapes  With --verify, enable broadcast, strided slices and symbolic products\n"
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
}

namespace tessera {
int Invocation::options(int argc, char** argv, bool positional, Driver driver) {
    program = llvm::sys::fs::getMainExecutable(argv[0], nullptr);
    if (program.empty()) program = argv[0];
    if (driver == Driver::Embedded && utf8Path(argv[0]).is_absolute()) {
        std::error_code ec;
        auto path = std::filesystem::canonical(utf8Path(argv[0]), ec);
        if (!ec) program = path.u8string();
    } else if (driver == Driver::RunIR || driver == Driver::RunSource) {
        driverPrefix = {driver == Driver::RunIR ? "--run-ir" : "--run", argv[0], "--"};
    }
    quiet = positional;
    tessmem::compilation().binaryDirectory = utf8Path(program).parent_path();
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
            session.deferredLambda = true;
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
        if (arg == "--verify-stats") {
            verifierOptions().statistics = true;
            continue;
        }
        if (arg == "--experimental-verify-shapes") {
            verifierOptions().experimentalShapes = true;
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
            session.libraryRoots.push_back(utf8Path(argv[++i]));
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
    if ((verifierOptions().statistics || verifierOptions().experimentalShapes) && outputMode != OutputMode::Verify) {
        std::cerr << "--verify-stats and --experimental-verify-shapes require --verify\n";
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
}
