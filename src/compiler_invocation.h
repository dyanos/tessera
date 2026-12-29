#pragma once

#include "compiler_services.h"
#include "compiler_session.h"
#include "hot_reload.h"
#include "type_checker.h"
#include "verifier.h"

namespace tessera {

enum class Driver { Native, Embedded, RunIR, RunSource };

enum class OutputMode {
    Repl,
    Run,
    RunIR,
    SyntaxOnly,
    Expand,
    Verify,
    EmitIR,
    EmitObject,
    EmitExecutable
};

class Invocation {
public:
    int options(int argc, char** argv, bool positional, Driver driver = Driver::Native);
    OutputMode mode() const { return outputMode; }
    bool isMacroModule() const { return procMacroModule; }
    int interactive();
    int executeIR();
    int readImports();
    int combinePartials();
    int addWrappers();
    int loadMacros();
    int lex();
    int parse();
    int showExpansion();
    int hygiene();
    int sugar();
    int defaults();
    int enums();
    int interfaces();
    int captures();
    int target();
    int types();
    int verify();
    int codegen();
    int entry();
    int checkIR();
    int optimize();
    int writeIR();
    int writeObject();
    int linkExecutable();
    int execute();

private:
    CompilerSession session;
    std::string program;
    std::string memoryMap;
    std::vector<std::string> driverPrefix;
    std::vector<std::string> compilerOptions;
    bool quiet = false;
    OutputMode outputMode = OutputMode::EmitExecutable;
    std::string inputFile;
    std::string outputFile;
    std::vector<std::string> linkLibraries;
    std::vector<std::string> linkPaths;
    std::vector<std::string> runtimeArgs;
    int optLevel = -1;
    bool marchNative = false;
    bool debugInfo = false;
    bool staticRuntime = false;
    bool leakCheck = false;
    bool procMacroModule = false;
    bool hotReload = false;
    std::string hotEntry;
    std::filesystem::path hotBuild;
    hot_reload::SourceSnapshot initialSnapshot;
    std::string code;
    std::vector<Token> tokens;
    std::unique_ptr<ASTNode> ast;
    passes::HostTarget hostTarget;
    frame::Bindings bindings;
    std::unique_ptr<TypeChecker> checker;
    std::string entryName;
};

}
