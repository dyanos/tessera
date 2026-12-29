#include "debug_info.h"
#include "compiler_output.h"
#include "compiler_services.h"
#include <llvm/IR/Module.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Program.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace tessera::passes {
namespace {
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

}

bool writeObjectToFile(llvm::Module& module, const std::string& outputPath, bool announce) {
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

namespace {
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

#ifdef _WIN32
std::filesystem::path msvcLinkerIn(const std::filesystem::path& bin) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(bin / "cl.exe", ec) ||
        !std::filesystem::is_regular_file(bin / "link.exe", ec)) {
        return {};
    }
    auto linker = std::filesystem::absolute(bin / "link.exe", ec);
    return ec ? std::filesystem::path{} : linker;
}

std::vector<std::filesystem::path> subdirectories(const std::filesystem::path& root) {
    std::vector<std::filesystem::path> directories;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(root, ec), end; it != end && !ec; it.increment(ec)) {
        if (it->is_directory(ec)) directories.push_back(it->path());
    }
    return directories;
}

std::filesystem::path installedMsvcLinker() {
    std::filesystem::path bestVersion;
    std::filesystem::path bestLinker;
    for (auto variable : {"ProgramFiles", "ProgramFiles(x86)"}) {
        const auto base = getEnvironmentVariable(variable);
        if (base.empty()) continue;
        for (const auto& release : subdirectories(std::filesystem::path(base) / "Microsoft Visual Studio")) {
            for (const auto& edition : subdirectories(release)) {
                for (const auto& version : subdirectories(edition / "VC" / "Tools" / "MSVC")) {
                    if (version.filename() <= bestVersion) continue;
                    auto linker = msvcLinkerIn(version / "bin" / "Hostx64" / "x64");
                    if (linker.empty()) continue;
                    bestLinker = linker;
                    bestVersion = version.filename();
                }
            }
        }
    }
    return bestLinker;
}
#endif
}

std::filesystem::path findWindowsLinker() {
#ifdef _WIN32
    const auto toolset = getEnvironmentVariable("VCToolsInstallDir");
    if (!toolset.empty()) {
        auto linker = msvcLinkerIn(std::filesystem::path(toolset) / "bin" / "Hostx64" / "x64");
        if (!linker.empty()) return linker;
    }
    if (auto compiler = llvm::sys::findProgramByName("cl.exe")) {
        auto bin = std::filesystem::u8path(*compiler).parent_path();
        if (bin.filename() == "x64") {
            auto linker = msvcLinkerIn(bin);
            if (!linker.empty()) return linker;
        }
    }
    auto installed = installedMsvcLinker();
    if (!installed.empty()) return installed;
#endif
    return "link.exe";
}

namespace {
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

}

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

    const auto compiler = std::find_if(runtimeLibrariesToCopy.begin(), runtimeLibrariesToCopy.end(),
        [](const auto& path) { return path.filename() == "System.Compiler.dll"; });
    if (compiler != runtimeLibrariesToCopy.end()) {
        const auto manifest = compiler->parent_path() / "System.Compiler.res";
        std::error_code ec;
        if (std::filesystem::is_regular_file(manifest, ec)) {
            linkArgs.push_back(quoteCommandArg(manifest.string()));
            runtimeLibrariesToCopy.push_back(manifest);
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
