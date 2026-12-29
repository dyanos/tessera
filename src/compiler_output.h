#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace llvm { class Module; }

namespace tessera::passes {
std::filesystem::path findWindowsLinker();
bool writeObjectToFile(llvm::Module& module, const std::string& outputPath, bool announce = true);
bool writeExecutableToFile(llvm::Module& module, const std::string& outputPath,
                           const std::vector<std::string>& linkLibraries,
                           const std::vector<std::string>& linkPaths, bool staticRuntime);
}
