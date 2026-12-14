#include "hot_reload.h"
#include "hot_reload_ir.h"

#include <llvm/ADT/SmallString.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/SHA256.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace hot_reload {
namespace fs = std::filesystem;
namespace {

void appendField(std::string& output, const std::string& field) {
    output += std::to_string(field.size()) + ':' + field;
}

bool writeFile(const fs::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    return !!file;
}

bool matchesFile(const fs::path& path, const std::string& text) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::ostringstream contents;
    contents << file.rdbuf();
    return !file.bad() && contents.str() == text;
}

fs::path generationDirectory(const fs::path& root, unsigned number) {
    return root / ("generation-" + std::to_string(number));
}

void removeDirectory(const fs::path& path) {
    if (path.empty()) return;
    std::error_code ignored;
    fs::remove_all(path, ignored);
}

#ifdef _WIN32

struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};

std::wstring quoteWindows(const std::wstring& arg) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        result.append(slashes * (ch == L'"' ? 2 : 1), L'\\');
        slashes = 0;
        if (ch == L'"') result += L'\\';
        result += ch;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

int compileCandidate(const fs::path& compiler, const std::vector<std::string>& options,
                     const fs::path& directory, const fs::path& workingDirectory,
                     const std::atomic<bool>& stopping) {
    std::wstring command = quoteWindows(compiler.native());
    for (const auto& arg : options) {
        command += L" " + quoteWindows(fs::u8path(arg).native());
    }
    command += L" " + quoteWindows(L"--hot-build=" + directory.native());

    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation,
                                               &limits, sizeof(limits))) {
        std::cerr << "hot reload: unable to create compiler job (" << GetLastError() << ")\n";
        return 1;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(compiler.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_SUSPENDED, nullptr, workingDirectory.c_str(), &startup, &child)) {
        std::cerr << "hot reload: unable to start compiler (" << GetLastError() << ")\n";
        return 1;
    }
    Handle process{child.hProcess};
    Handle thread{child.hThread};
    if (!AssignProcessToJobObject(job.value, process.value)) {
        std::cerr << "hot reload: unable to contain compiler (" << GetLastError() << ")\n";
        TerminateProcess(process.value, 1);
        WaitForSingleObject(process.value, INFINITE);
        return 1;
    }
    if (ResumeThread(thread.value) == static_cast<DWORD>(-1)) {
        TerminateJobObject(job.value, 1);
        WaitForSingleObject(process.value, INFINITE);
        return 1;
    }

    while (!stopping.load()) {
        const DWORD result = WaitForSingleObject(process.value, 50);
        if (result == WAIT_OBJECT_0) {
            DWORD exitCode = 1;
            return GetExitCodeProcess(process.value, &exitCode) ? static_cast<int>(exitCode) : 1;
        }
        if (result == WAIT_FAILED) break;
    }
    TerminateJobObject(job.value, 1);
    WaitForSingleObject(process.value, INFINITE);
    return 1;
}

struct Generation {
    using Entry = int32_t (*)(int32_t);
    unsigned number;
    fs::path directory;
    SourceSnapshot source;
    HMODULE library = nullptr;
    Entry entry = nullptr;

    ~Generation() {
        if (library) FreeLibrary(library);
        removeDirectory(directory);
    }

    bool load() {
        library = LoadLibraryExW((directory / "entry.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library) entry = reinterpret_cast<Entry>(GetProcAddress(library, exportSymbol));
        if (!entry) {
            std::cerr << "hot reload: unable to load " << exportSymbol << " (" << GetLastError() << ")\n";
        }
        return entry != nullptr;
    }
};

#endif
}

void SourceSnapshot::recordFile(const fs::path& path, const std::string& source) {
    llvm::SHA256 hash;
    hash.update(source);
    appendField(contents, path.generic_string());
    appendField(contents, llvm::toHex(hash.final()));
}

void SourceSnapshot::recordImport(const fs::path& from, const std::string& target,
                                  const fs::path& resolved, bool exists) {
    appendField(imports, from.generic_string());
    appendField(imports, target);
    std::error_code error;
    const auto canonical = fs::weakly_canonical(resolved, error);
    appendField(imports, (error ? resolved : canonical).generic_string());
    imports += exists ? '1' : '0';
}

bool SourceSnapshot::operator==(const SourceSnapshot& other) const {
    return readable == other.readable && imports == other.imports && contents == other.contents;
}

bool buildLibrary(llvm::Module& library, llvm::TargetMachine& target, const fs::path& linker,
                  const fs::path& directory, const std::string& stableIR, const SourceSnapshot& snapshot) {
#ifdef _WIN32
    std::error_code error;
    fs::create_directories(directory, error);
    if (error) {
        std::cerr << "hot reload: unable to create library directory: " << error.message() << '\n';
        return false;
    }
    const auto object = (directory / "entry.obj").string();
    {
        llvm::raw_fd_ostream output(object, error);
        llvm::legacy::PassManager passes;
        if (error || target.addPassesToEmitFile(passes, output, nullptr, llvm::CodeGenFileType::ObjectFile)) {
            std::cerr << "hot reload: unable to emit library object\n";
            return false;
        }
        passes.run(library);
        output.close();
        if (output.has_error()) return false;
    }
    const std::string program = linker.string();
    const std::string destination = "/OUT:" + (directory / "entry.dll").string();
    const llvm::StringRef args[] = {program, "/NOLOGO", "/DLL", "/NOENTRY", "/NODEFAULTLIB",
                                   "/NOIMPLIB", "/MACHINE:X64", destination, object};
    std::string linkerError;
    if (llvm::sys::ExecuteAndWait(program, args, std::nullopt, {}, 0, 0, &linkerError) != 0) {
        std::cerr << "hot reload: DLL link failed " << linkerError << '\n';
        return false;
    }
    if (!writeFile(directory / "host.ll", stableIR) ||
        !writeFile(directory / "imports", snapshot.imports) ||
        !writeFile(directory / "contents", snapshot.contents)) {
        std::cerr << "hot reload: unable to write library metadata\n";
        return false;
    }
    return true;
#else
    return false;
#endif
}

struct Session::State {
    fs::path root;
#ifdef _WIN32
    std::unique_ptr<Generation> active;
    std::unique_ptr<Generation> pending;
    std::mutex mutex;
    std::atomic<bool> stopping{false};
    std::atomic<bool> recheck{false};
    std::thread watcher;
    SnapshotReader readSnapshot;

    SourceSnapshot read() const {
        try {
            return readSnapshot();
        } catch (const fs::filesystem_error&) {
            SourceSnapshot unavailable;
            unavailable.readable = false;
            return unavailable;
        }
    }

    void watch(const std::string& stableIR, const SourceSnapshot& initial,
               const fs::path& compiler, const std::vector<std::string>& options, const fs::path& workingDirectory) {
        using namespace std::chrono_literals;
        SourceSnapshot previous = initial;
        unsigned number = 0;
        while (!stopping.load()) {
            std::this_thread::sleep_for(100ms);
            if (stopping.load()) break;
            SourceSnapshot observed = read();
            const bool retryPrevious = recheck.exchange(false);
            if (observed == previous && !retryPrevious) continue;
            std::unique_ptr<Generation> superseded;
            {
                std::lock_guard lock(mutex);
                superseded = std::move(pending);
            }
            const bool retry = superseded || retryPrevious;
            superseded.reset();
            std::this_thread::sleep_for(100ms);
            if (stopping.load()) break;
            observed = read();
            if (observed == previous && !retry) continue;
            previous = observed;
            if (!observed.readable) {
                std::cerr << "hot reload: rejected generation: source is unavailable\n";
                continue;
            }
            if (observed.imports != initial.imports) {
                std::cerr << "hot reload: restart required: import resolution changed\n";
                continue;
            }
            auto candidate = std::make_unique<Generation>();
            candidate->number = ++number;
            candidate->directory = generationDirectory(root, number);
            const int result = compileCandidate(compiler, options, candidate->directory, workingDirectory, stopping);
            if (result != 0) {
                if (!stopping.load() && result != restartRequiredExit) {
                    std::cerr << "hot reload: rejected generation " << number << '\n';
                }
                continue;
            }
            if (stopping.load()) break;
            if (!(read() == observed) || !matchesFile(candidate->directory / "contents", observed.contents) ||
                !matchesFile(candidate->directory / "imports", observed.imports)) {
                previous = {};
                std::cerr << "hot reload: discarded stale generation " << number << '\n';
                continue;
            }
            if (!matchesFile(candidate->directory / "host.ll", stableIR)) {
                std::cerr << "hot reload: restart required: initial program changed\n";
                continue;
            }
            if (!candidate->load()) {
                std::cerr << "hot reload: rejected generation " << number << '\n';
                continue;
            }
            if (!(read() == observed)) {
                previous = {};
                std::cerr << "hot reload: discarded stale generation " << number << '\n';
                continue;
            }
            candidate->source = std::move(observed);
            std::lock_guard lock(mutex);
            pending = std::move(candidate);
        }
    }

    int32_t invoke(int32_t value) {
        std::unique_ptr<Generation> retired;
        {
            std::lock_guard lock(mutex);
            if (pending) {
                if (read() == pending->source) {
                    retired = std::exchange(active, std::move(pending));
                    std::cerr << "hot reload: applied generation " << active->number << '\n';
                } else {
                    retired = std::move(pending);
                    recheck.store(true);
                    std::cerr << "hot reload: discarded stale generation " << retired->number << '\n';
                }
            }
        }
        retired.reset();
        return active->entry(value);
    }
#endif
};

thread_local Session::State* Session::executing = nullptr;

Session::Session() : state(std::make_unique<State>()) {
    llvm::SmallString<128> path;
    if (const auto error = llvm::sys::fs::createUniqueDirectory("tess-hot", path)) {
        std::cerr << "hot reload: unable to create session directory: " << error.message() << '\n';
    } else {
        state->root = fs::u8path(path.str().str());
    }
}

Session::~Session() {
#ifdef _WIN32
    if (executing == state.get()) executing = nullptr;
    state->stopping.store(true);
    if (state->watcher.joinable()) state->watcher.join();
    state->pending.reset();
    state->active.reset();
#endif
    removeDirectory(state->root);
}

fs::path Session::initialDirectory() const {
    return state->root.empty() ? fs::path{} : generationDirectory(state->root, 0);
}

bool Session::start(const std::string& stableIR, SourceSnapshot initial, SnapshotReader readSnapshot,
                    fs::path compiler, std::vector<std::string> compilerOptions, fs::path workingDirectory) {
#ifdef _WIN32
    auto candidate = std::make_unique<Generation>();
    candidate->number = 0;
    candidate->directory = initialDirectory();
    if (candidate->directory.empty() || !candidate->load()) return false;
    state->active = std::move(candidate);
    state->readSnapshot = std::move(readSnapshot);
    state->watcher = std::thread(&State::watch, state.get(), stableIR, std::move(initial),
                                std::move(compiler), std::move(compilerOptions), std::move(workingDirectory));
    executing = state.get();
    return true;
#else
    return false;
#endif
}

int32_t Session::dispatch(int32_t value) {
#ifdef _WIN32
    if (executing) return executing->invoke(value);
#endif
    std::cerr << "hot reload: entry called outside the execution thread\n";
    std::abort();
}

}
