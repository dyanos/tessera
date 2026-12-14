#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace llvm {
class Module;
class TargetMachine;
}

namespace hot_reload {

inline constexpr int restartRequiredExit = 3;

struct SourceSnapshot {
    std::string imports;
    std::string contents;
    bool readable = true;

    void recordFile(const std::filesystem::path& path, const std::string& contents);
    void recordImport(const std::filesystem::path& from, const std::string& target,
                      const std::filesystem::path& resolved, bool exists);
    bool operator==(const SourceSnapshot& other) const;
};

bool buildLibrary(llvm::Module& library, llvm::TargetMachine& target,
                  const std::filesystem::path& linker, const std::filesystem::path& directory,
                  const std::string& stableIR, const SourceSnapshot& snapshot);

class Session {
public:
    using SnapshotReader = std::function<SourceSnapshot()>;

    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    std::filesystem::path initialDirectory() const;
    bool start(const std::string& stableIR, SourceSnapshot initial, SnapshotReader readSnapshot,
               std::filesystem::path compiler, std::vector<std::string> compilerOptions,
               std::filesystem::path workingDirectory);
    static int32_t dispatch(int32_t value);

private:
    struct State;
    std::unique_ptr<State> state;
    static thread_local State* executing;
};

}
