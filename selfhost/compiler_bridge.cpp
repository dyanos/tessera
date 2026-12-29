#include "compiler_invocation.h"

#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

#ifdef _WIN32
#define TESS_PASS extern "C" __declspec(dllexport)
#else
#define TESS_PASS extern "C" __attribute__((visibility("default")))
#endif

namespace {
using tessera::Driver;
using tessera::Invocation;
using tessera::OutputMode;

thread_local std::unique_ptr<Invocation> task;

template<class F>
int guarded(F operation) noexcept {
    try {
        return operation();
    } catch (const std::exception& error) {
        std::cerr << "Compiler error: " << error.what() << '\n';
    } catch (...) {
        std::cerr << "Compiler error: unknown exception\n";
    }
    return 1;
}

int invoke(int (Invocation::*pass)()) {
    if (!task) return 1;
    return guarded([&] { return (task.get()->*pass)(); });
}

int execute(int (Invocation::*pass)()) {
    auto parent = std::move(task);
    if (!parent) return 1;
    int status = guarded([&] { return (parent.get()->*pass)(); });
    task = std::move(parent);
    return status;
}

int begin(char* program, int count, char** args, bool positional, Driver driver) {
    return guarded([&] {
        if (!program || count < 0 || (count && !args) || task) return 1;
        std::vector<char*> argv{program};
        char emit[] = "--emit-ir";
        char output[] = "-o";
        if (positional) {
            if (count < 3) return 1;
            argv.insert(argv.end(), {emit, args[0], output, args[1]});
            args += 3;
            count -= 3;
        }
        if (count) argv.insert(argv.end(), args, args + count);
        argv.push_back(nullptr);
        auto invocation = std::make_unique<Invocation>();
        int status = invocation->options(static_cast<int>(argv.size() - 1), argv.data(), positional, driver);
        if (status < 0) task = std::move(invocation);
        return status;
    });
}
}

TESS_PASS int tess_pass_begin(char* program, int count, char** args, bool positional) {
    return begin(program, count, args, positional, Driver::Embedded);
}

TESS_PASS int tess_pass_begin_ir(char* program, int count, char** args, bool positional) {
    return begin(program, count, args, positional, Driver::RunIR);
}

TESS_PASS int tess_pass_begin_source(char* program, int count, char** args, bool positional) {
    return begin(program, count, args, positional, Driver::RunSource);
}

TESS_PASS int tess_pass_end(int status) {
    task.reset();
    return status;
}

TESS_PASS bool tess_pass_is(const char* mode) {
    if (!task || !mode) return false;
    const std::string_view name(mode);
    if (name == "macro-module") return task->isMacroModule();
    switch (task->mode()) {
    case OutputMode::Repl: return name == "repl";
    case OutputMode::RunIR: return name == "run-ir";
    case OutputMode::Expand: return name == "expand";
    case OutputMode::SyntaxOnly: return name == "syntax";
    case OutputMode::Verify: return name == "verify";
    case OutputMode::EmitIR: return name == "llvm";
    case OutputMode::EmitObject: return name == "object";
    case OutputMode::EmitExecutable: return name == "executable";
    case OutputMode::Run: return name == "run";
    }
    return false;
}

TESS_PASS int tess_pass_repl() { return invoke(&Invocation::interactive); }
TESS_PASS int tess_pass_run_ir() { return execute(&Invocation::executeIR); }
TESS_PASS int tess_pass_imports() { return invoke(&Invocation::readImports); }
TESS_PASS int tess_pass_partials() { return invoke(&Invocation::combinePartials); }
TESS_PASS int tess_pass_wrappers() { return invoke(&Invocation::addWrappers); }
TESS_PASS int tess_pass_macros() { return invoke(&Invocation::loadMacros); }
TESS_PASS int tess_pass_lex() { return invoke(&Invocation::lex); }
TESS_PASS int tess_pass_parse() { return invoke(&Invocation::parse); }
TESS_PASS int tess_pass_expand() { return invoke(&Invocation::showExpansion); }
TESS_PASS int tess_pass_hygiene() { return invoke(&Invocation::hygiene); }
TESS_PASS int tess_pass_sugar() { return invoke(&Invocation::sugar); }
TESS_PASS int tess_pass_defaults() { return invoke(&Invocation::defaults); }
TESS_PASS int tess_pass_enums() { return invoke(&Invocation::enums); }
TESS_PASS int tess_pass_interfaces() { return invoke(&Invocation::interfaces); }
TESS_PASS int tess_pass_captures() { return invoke(&Invocation::captures); }
TESS_PASS int tess_pass_target() { return invoke(&Invocation::target); }
TESS_PASS int tess_pass_types() { return invoke(&Invocation::types); }
TESS_PASS int tess_pass_verify() { return invoke(&Invocation::verify); }
TESS_PASS int tess_pass_codegen() { return invoke(&Invocation::codegen); }
TESS_PASS int tess_pass_entry() { return invoke(&Invocation::entry); }
TESS_PASS int tess_pass_check_ir() { return invoke(&Invocation::checkIR); }
TESS_PASS int tess_pass_optimize() { return invoke(&Invocation::optimize); }
TESS_PASS int tess_pass_write_ir() { return invoke(&Invocation::writeIR); }
TESS_PASS int tess_pass_write_object() { return invoke(&Invocation::writeObject); }
TESS_PASS int tess_pass_link() { return invoke(&Invocation::linkExecutable); }
TESS_PASS int tess_pass_execute() { return execute(&Invocation::execute); }
