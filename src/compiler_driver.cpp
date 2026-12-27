#include "compiler_driver.h"
#include "compiler_invocation.h"

int tessCompilerMain(int argc, char** argv) {
    using tessera::OutputMode;
    tessera::Invocation task;
    const int status = task.options(argc, argv, false);
    if (status >= 0) return status;
    const auto mode = task.mode();
    if (mode == OutputMode::Repl) return task.interactive();
    if (mode == OutputMode::RunIR) return task.executeIR();
    if (task.readImports() || task.combinePartials()) return 1;
    if (task.isMacroModule() ? task.addWrappers() : task.loadMacros()) return 1;
    if (task.lex() || task.parse()) return 1;
    if (mode == OutputMode::Expand) return task.showExpansion();
    if (task.hygiene() || task.sugar() || task.defaults() || task.enums() || task.interfaces() || task.captures())
        return 1;
    if (mode == OutputMode::SyntaxOnly) return 0;
    if (task.target() || task.types()) return 1;
    if (mode == OutputMode::Verify) return task.verify();
    if (task.codegen() || task.entry() || task.checkIR() || task.optimize()) return 1;
    switch (mode) {
    case OutputMode::EmitIR: return task.writeIR();
    case OutputMode::EmitObject: return task.writeObject();
    case OutputMode::EmitExecutable: return task.linkExecutable();
    case OutputMode::Run: return task.execute();
    default: return 1;
    }
}
