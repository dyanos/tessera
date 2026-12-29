#include "compiler_session.h"
#include "compiler_services.h"
#include "NativeRuntime.h"
#include "absolute_memory.h"
#include "ast.h"
#include "partial_types.h"
#include "type_checker.h"
#include "debug_info.h"
#include <llvm/ADT/SmallString.h>
#include <llvm/ExecutionEngine/Interpreter.h>
#include <llvm/ExecutionEngine/MCJIT.h>
#include <llvm/IR/Verifier.h>
#include "codegen.h"
#include "hot_reload.h"
#include "import_alias.h"
#include "lexer.h"
#include "llvm_compat.h"
#include "macro_expander.h"
#include "macro_proc.h"
#include "macro_typed.h"
#include "parser.h"
#include "source_map.h"
#include "utils.h"
#include <cstdint>
#include <iostream>
#include <mutex>
#include <sstream>
#include <streambuf>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/FileUtilities.h>
#include <llvm/Support/Process.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/Transforms/Utils/Mem2Reg.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// Declared in source_map.h (outside the anonymous namespace: the verifier and codegen use them).
std::vector<SourceLocation>& expandedLineMap() {
    return tessera::currentSession().sourceMap;
}

SourceLocation sourceLocationOf(int expandedLine) {
    const auto& map = expandedLineMap();
    if (expandedLine < 1 || static_cast<size_t>(expandedLine) > map.size()) return {};
    return map[static_cast<size_t>(expandedLine - 1)];
}

namespace tessera::passes {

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

void* NativeRuntimeLibrary::symbol(const std::string& name) const {
#ifdef _WIN32
    return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(module), name.c_str()));
#else
    return const_cast<llvm::sys::DynamicLibrary&>(library).getAddressOfSymbol(name.c_str());
#endif
}

bool loadNativeRuntime(const char* programName, NativeRuntimeLibrary& runtime) {
    const auto executable = utf8Path(programName);
#if defined(_WIN32)
    const char* runtimeFileName = "System.Native.dll";
#elif defined(__APPLE__)
    const char* runtimeFileName = "libSystem.Native.dylib";
#else
    const char* runtimeFileName = "libSystem.Native.so";
#endif
    runtime.path = executable.parent_path() / runtimeFileName;
    std::string runtimeLoadError;
    runtime.library = llvm::sys::DynamicLibrary::getPermanentLibrary(runtime.path.u8string().c_str(), &runtimeLoadError);
    if (!runtime.library.isValid()) {
        std::cerr << "Failed to load native runtime '" << runtime.path.string()
                  << "': " << runtimeLoadError << std::endl;
        return false;
    }
#ifdef _WIN32
    runtime.module = ::GetModuleHandleW(runtime.path.c_str());
    if (!runtime.module) {
        std::cerr << "Failed to get a Windows module handle for native runtime '"
                  << runtime.path.string() << "'." << std::endl;
        return false;
    }
#endif
    return true;
}

std::filesystem::path resolveImportPath(const std::filesystem::path& includingFile, const std::string& target,
                                        const std::filesystem::path* workingDirectory, csec_imports::ImportContext* imports = nullptr);

std::filesystem::path compilerPassLibrary(const NativeRuntimeLibrary& runtime) {
#ifdef _WIN32
    return runtime.path.parent_path() / "System.Compiler.dll";
#elif defined(__APPLE__)
    return runtime.path.parent_path() / "libSystem.Compiler.dylib";
#else
    return runtime.path.parent_path() / "libSystem.Compiler.so";
#endif
}

std::filesystem::path reserveTemporaryFile(const std::filesystem::path& directory, const std::string& pattern,
                                            llvm::FileRemover& cleanup, std::error_code& error) {
    llvm::SmallString<64> leaf;
    llvm::sys::fs::createUniquePath(pattern, leaf, false);
    const auto path = directory / leaf.str().str();
    const auto utf8 = path.u8string();
    llvm::raw_fd_ostream reserve(utf8, error, llvm::sys::fs::CD_CreateNew);
    if (error) return {};
    cleanup.setFile(utf8);
    return path;
}

static bool buildMacroIR(const std::string& compiler, const std::vector<std::string>& options,
                         const std::string& module, const std::filesystem::path& destination) {
    llvm::FileRemover removeIR;
    std::error_code ec;
    const auto temporaryPath = reserveTemporaryFile(destination.parent_path(), "macro-%%%%%%%%%%%%%%%%.tmp", removeIR, ec);
    if (ec) {
        std::cerr << "Error: cannot create temporary macro IR for " << module << ": " << ec.message() << '\n';
        return false;
    }
    const auto temporary = temporaryPath.u8string();
    const std::string log = temporary + ".log";
    llvm::FileRemover removeLog(log);
    std::vector<llvm::StringRef> args{compiler};
    for (const auto& arg : options) args.emplace_back(arg);
    args.insert(args.end(), {"--proc-macro-module", "--emit-ir", "-o", temporary, module});
    std::optional<llvm::StringRef> redirects[] = {std::nullopt, llvm::StringRef(log), llvm::StringRef(log)};
    std::string execError;
    int status = llvm::sys::ExecuteAndWait(compiler, args, std::nullopt, redirects, 0, 0, &execError);
    uint64_t size = 0;
    if (status != 0 || llvm::sys::fs::file_size(temporary, size) || size == 0) {
        std::cerr << "Error: building macro module " << module << " failed";
        if (!execError.empty()) std::cerr << ": " << execError;
        std::cerr << '\n' << read_utf8_file(log) << '\n';
        return false;
    }
    std::filesystem::rename(temporaryPath, destination, ec);
    if (ec) {
        if (std::filesystem::is_regular_file(destination, ec)) return true;
        std::cerr << "Error: cannot publish macro IR for " << module << ": " << ec.message() << '\n';
        return false;
    }
    removeIR.releaseFile();
    return true;
}

bool prepareProcMacros(const char* programName, const std::string& inputFile,
                       const std::vector<std::string>& driverPrefix) {
    auto& modules = macros::procModulePaths();
    if (modules.empty()) return true;
    NativeRuntimeLibrary runtime;
    if (!loadNativeRuntime(programName, runtime)) return false;
    const std::string compiler(programName);
    std::error_code ec;
    std::ostringstream driver;
    auto identify = [&](const std::filesystem::path& path) {
        driver << '|' << path.u8string() << ':' << std::filesystem::file_size(path, ec)
               << ':' << static_cast<std::uint64_t>(std::filesystem::last_write_time(path, ec).time_since_epoch().count());
    };
    identify(utf8Path(compiler));
    if (!driverPrefix.empty()) identify(utf8Path(driverPrefix.at(1)));
    std::vector<std::string> options(driverPrefix);
    for (const auto& root : currentSession().libraryRoots) {
        options.emplace_back("--lib-path");
        options.push_back(root.u8string());
    }
    for (const auto& arg : options) driver << '|' << arg.size() << ':' << arg;
    const auto passLibrary = compilerPassLibrary(runtime);
    if (std::filesystem::exists(passLibrary, ec)) identify(passLibrary);
    std::filesystem::path cacheDir;
    for (const std::string& module : modules) {
        const std::string text = read_utf8_file(module);
        try {
            if (macros::registerTypedModule(text)) continue;
        } catch (const macros::MacroError& e) {
            std::cerr << module << ":" << e.line << ":" << e.column << ": " << e.what() << std::endl;
            return false;
        }
        if (cacheDir.empty()) {
            auto env = llvm::sys::Process::GetEnv("CSEC_CACHE");
            cacheDir = env && !env->empty() ? utf8Path(*env)
                : std::filesystem::absolute(utf8Path(inputFile), ec).parent_path() / ".tess-cache";
        }
        hot_reload::SourceSnapshot dependencies;
        const auto cwd = std::filesystem::current_path();
        expandImports(utf8Path(module), &dependencies, &cwd);
        std::ostringstream key;
        key << std::hex << std::hash<std::string>{}(dependencies.imports + "|" + dependencies.contents + driver.str());
        const std::filesystem::path stem = std::filesystem::u8path(module).stem();
        const std::filesystem::path irPath = cacheDir / utf8Path(stem.u8string() + "-" + key.str() + ".ll");
        if (!std::filesystem::is_regular_file(irPath, ec)) {
            std::filesystem::create_directories(cacheDir, ec);
            if (ec) {
                std::cerr << "Error: cannot create macro cache '" << cacheDir.u8string() << "': " << ec.message() << '\n';
                return false;
            }
            if (!buildMacroIR(compiler, options, module, irPath)) return false;
        }
        std::string error;
        if (!macros::loadProcModule(irPath.u8string(), [&runtime](const std::string& name) { return runtime.symbol(name); }, error)) {
            std::cerr << "Error: " << error << std::endl;
            return false;
        }
    }
    return true;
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
    return currentSession().importErrors;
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
    const std::filesystem::path* workingDirectory,
    csec_imports::ImportContext* imports) {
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
    auto custom = csec_imports::findLibraryModule(target, currentSession().libraryRoots);
    if (!custom.empty()) {
        if (imports) imports->library(custom, target);
        return custom;
    }
    if (char* library = csec_find_library_module(target.c_str())) {
        std::string found = library;
        csec_free(library);
        if (!found.empty()) {
            auto path = utf8Path(found);
            if (imports) imports->library(path, target);
            return path;
        }
    }
    return candidates.front();
}

std::string expandImports(
    const std::filesystem::path& inputPath,
    csec_imports::ImportContext& imports,
    hot_reload::SourceSnapshot* snapshot,
    const std::filesystem::path* workingDirectory) {
    const bool quiet = workingDirectory != nullptr;
    std::error_code ec;
    auto canonicalPath = std::filesystem::weakly_canonical(inputPath, ec);
    if (ec) {
        canonicalPath = std::filesystem::absolute(inputPath, ec);
    }
    if (ec) {
        canonicalPath = inputPath;
    }

    for (const auto& active : imports.active) {
        if (active == canonicalPath) {
            if (snapshot) snapshot->readable = false;
            if (!quiet) std::cerr << "Import cycle detected at " << canonicalPath.string() << std::endl;
            return "";
        }
    }
    if (imports.included.count(canonicalPath)) return "";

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
                const auto path = resolveImportPath(canonicalPath, target, workingDirectory, &imports);
                std::error_code existsEc;
                const bool exists = std::filesystem::is_regular_file(path, existsEc);
                if (snapshot) snapshot->recordImport(canonicalPath, target, path, exists);
                return exists ? path : std::filesystem::path{};
            },
            readSource, errors, canonicalPath, imports);
        if (!quiet) {
            for (const auto& error : errors) {
                importErrors().push_back(canonicalPath.string() + ": " + error);
            }
        }
    }

    imports.active.push_back(canonicalPath);
    imports.included.insert(canonicalPath);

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
            auto importPath = resolveImportPath(canonicalPath, target, workingDirectory, &imports);
            std::error_code importEc;
            const bool exists = std::filesystem::is_regular_file(importPath, importEc);
            if (target == "std.memory" && !quiet) {
                try {
                    if (!exists || !csec_imports::splitImport(trimmedLine.substr(6)).alias.empty())
                        throw std::runtime_error("expected direct import std.memory from the compiler library");
                    tessmem::compilation().loadModule(importPath, readSource(importPath));
                    tessmem::compilation().directImports.emplace(canonicalPath.string(), lineNumber);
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
                const std::string imported = expandImports(importPath, imports, snapshot, workingDirectory);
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

    imports.active.pop_back();
    return output;
}

std::string expandImports(const std::filesystem::path& inputPath, hot_reload::SourceSnapshot* snapshot,
                          const std::filesystem::path* workingDirectory) {
    csec_imports::ImportContext imports;
    return expandImports(inputPath, imports, snapshot, workingDirectory);
}

std::string expandImports(const std::string& inputFile, hot_reload::SourceSnapshot* snapshot) {
    return expandImports(snapshot ? utf8Path(inputFile) : std::filesystem::path(inputFile), snapshot, nullptr);
}

bool writeIRToFile(llvm::Module& module, const std::string& outputPath, bool announce) {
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

void initializeNativeTarget() {
    static std::once_flag initialized;
    std::call_once(initialized, [] {
        LLVMLinkInMCJIT();
        LLVMLinkInInterpreter();
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();
    });
}

HostTarget createHostTarget(bool nativeCpu, std::string* error) {
    initializeNativeTarget();
    HostTarget host;
    const llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
    std::string message;
    const llvm::Target* target = csec_llvm::lookupTarget(triple, message);
    if (!target) {
        if (error) *error = std::move(message);
        return host;
    }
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

bool addProcWrappers(std::string& code) {
    if (!macros::procModulePaths().empty()) {
        std::cerr << "Error: a macro module cannot use 'import macro'" << std::endl;
        return false;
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
            return false;
        }
    }
    catch (const std::exception& e) {
        std::cerr << "Parsing failed: " << e.what() << std::endl;
        return false;
    }
    macros::registry().resetUserMacros();
    code += '\n' + wrappers;
    return true;
}

bool checkInput(const std::string& inputFile, const std::string& code) {
    if (!importErrors().empty()) {
        for (const auto& error : importErrors()) {
            std::cerr << "Error: " << error << std::endl;
        }
        return false;
    }
    if (code.empty()) {
        std::error_code ec;
        if (!std::filesystem::exists(inputFile, ec) || !std::filesystem::is_regular_file(inputFile, ec)) {
            std::cerr << "Unable to read input file: " << inputFile << std::endl;
            return false;
        }
    }
    return true;
}

bool mergePartials(std::string& code) {
    std::string partialError;
    if (!csec_imports::mergePartialTypes(code, partialError, &expandedLineMap())) {
        std::cerr << "Error: " << partialError << std::endl;
        return false;
    }
    return true;
}

bool checkTokens(const std::vector<Token>& tokens) {
    bool lexFailed = false;
    for (const auto& token : tokens) {
        if (token.type == TokenType::UNKNOWN) {
            std::cerr << "Lexing failed: unknown token '" << token.value
                      << "' at line " << token.line << ", column " << token.column << std::endl;
            lexFailed = true;
        }
    }
    return !lexFailed;
}

bool configureTarget(HostTarget& hostTarget, ASTNode* ast, const std::string& memoryMap) {
    if (hostTarget.machine) {
        auto& targetModule = *tessera::currentSession().codegen().module;
        csec_llvm::setTargetTriple(targetModule, hostTarget.machine->getTargetTriple());
        targetModule.setDataLayout(hostTarget.machine->createDataLayout());
    }

    if (tessmem::compilation().used || !memoryMap.empty()) {
        try {
            if (!hostTarget.machine || !tessmem::compilation().enabled)
                throw std::runtime_error("memory regions require an LLVM AOT target");
            tessmem::compilation().check(ast, memoryMap, hostTarget.machine->getTargetTriple().str());
        } catch (const std::exception& error) {
            std::cerr << "Memory error: " << error.what() << '\n';
            return false;
        }
    }
    return true;
}

bool checkTypes(ASTNode* ast, TypeChecker& typeChecker) {
    ast->accept(typeChecker);
    if (typeChecker.hasErrors()) {
        std::cerr << "Type checking found " << typeChecker.getErrorCount()
                  << " error(s). Aborting code generation." << std::endl;
        return false;
    }
    return true;
}

bool finalizeEntry(CodeGenerator& codeGen, std::string& entryName) {
    codeGen.finalizeOwnershipFunctions();
    llvm::Function* runtimeEntry = rebuildRuntimeMain(codeGen);
    entryName = runtimeEntry ? runtimeEntry->getName().str() : "";
    if (codeGen.errorCount > 0) {
        for (llvm::Function& function : *codeGen.module) {
            for (llvm::BasicBlock& block : function) block.dropAllReferences();
        }
        codeGen.module->dropAllReferences();
        return false;
    }
    if (codeGen.mainFunction && !codeGen.mainFunction->empty()) {
        llvm::BasicBlock& rootEntry = codeGen.mainFunction->getEntryBlock();
        if (!csec_llvm::terminatorOrNull(&rootEntry)) {
            llvm::IRBuilder<> rootBuilder(&rootEntry);
            rootBuilder.CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(codeGen.context), 0));
        }
    }
    return true;
}

bool verifyIR(CodeGenerator& codeGen) {
    codeGen.stripFreshTensorMarks();
    codeGen.elideConstantRefcounts();
    debuginfo::finalize();
    if (llvm::verifyModule(*codeGen.module, &llvm::errs())) {
        std::cerr << "Generated LLVM IR is invalid. Aborting execution." << std::endl;
        // Debug aid: CSEC_DUMP_INVALID_IR=<path> writes the rejected module for inspection.
        const char* path = std::getenv("CSEC_DUMP_INVALID_IR");
        const std::string dumpPath = path ? path : "";
        if (!dumpPath.empty()) {
            std::error_code dumpError;
            llvm::raw_fd_ostream dump(dumpPath, dumpError, llvm::sys::fs::OF_Text);
            if (!dumpError) codeGen.module->print(dump, nullptr);
        }
        return false;
    }
    return true;
}

bool generateIR(ASTNode* ast) {
    tessera::currentSession().codegen().generatingCode = true;
    {
        ErrorLineCounter codegenErrors(std::cerr);
        ast->codegen();
        tessera::currentSession().codegen().errorCount = std::max(tessera::currentSession().codegen().errorCount, codegenErrors.count());
    }
    if (tessera::currentSession().codegen().errorCount > 0) {
        std::cerr << "Code generation found " << tessera::currentSession().codegen().errorCount
                  << " error(s)." << std::endl;
        return false;
    }
    return true;
}

void optimizeIR(CodeGenerator& codeGen, llvm::TargetMachine* machine, int optLevel, bool interpreterRun) {
    llvm::PassBuilder PB(machine);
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
}

}
