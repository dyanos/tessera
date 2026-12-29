#pragma once

#include "token.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <llvm/Support/DynamicLibrary.h>
#include <llvm/Target/TargetMachine.h>

class TypeChecker;
class ASTNode;
class CodeGenerator;
namespace hot_reload { struct SourceSnapshot; }
namespace llvm { class FileRemover; }

namespace tessera::passes {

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

void initializeNativeTarget();
HostTarget createHostTarget(bool nativeCpu, std::string* error = nullptr);

struct NativeRuntimeLibrary {
    std::filesystem::path path;
    llvm::sys::DynamicLibrary library;
#ifdef _WIN32
    void* module = nullptr;
#endif
    void* symbol(const std::string& name) const;
};

bool loadNativeRuntime(const char* programName, NativeRuntimeLibrary& runtime);
std::filesystem::path utf8Path(const std::string& utf8);
std::filesystem::path reserveTemporaryFile(const std::filesystem::path& directory, const std::string& pattern,
                                            llvm::FileRemover& cleanup, std::error_code& error);
std::vector<std::string>& importErrors();
std::string expandImports(const std::filesystem::path& inputPath,
                          hot_reload::SourceSnapshot* snapshot,
                          const std::filesystem::path* workingDirectory);
std::string expandImports(const std::string& inputFile, hot_reload::SourceSnapshot* snapshot = nullptr);
std::filesystem::path compilerPassLibrary(const NativeRuntimeLibrary& runtime);
bool prepareProcMacros(const char* programName, const std::string& inputFile,
                       const std::vector<std::string>& driverPrefix);
bool addProcWrappers(std::string& code);
bool checkInput(const std::string& inputFile, const std::string& code);
bool mergePartials(std::string& code);
bool checkTokens(const std::vector<Token>& tokens);
bool configureTarget(HostTarget& hostTarget, ASTNode* ast, const std::string& memoryMap);
bool checkTypes(ASTNode* ast, TypeChecker& typeChecker);
bool finalizeEntry(CodeGenerator& codeGen, std::string& entryName);
bool verifyIR(CodeGenerator& codeGen);
bool generateIR(ASTNode* ast);
llvm::Function* rebuildRuntimeMain(CodeGenerator& codeGen);
void optimizeIR(CodeGenerator& codeGen, llvm::TargetMachine* machine, int optLevel, bool interpreterRun);
bool writeIRToFile(llvm::Module& module, const std::string& outputPath, bool announce = true);

}
