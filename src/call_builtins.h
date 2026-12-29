#pragma once

#include <string>
#include <vector>

namespace call_resolution {
enum class Family {
    None, IO, Runtime, Microthread, DynamicLibrary, Simulation, Ode, ScalarMath, MathFallback
};

struct RuntimeArgument {
    enum class Kind { String, Int, Long };
    Kind kind;
    const char* castName = nullptr;
};

struct RuntimeCall {
    enum class Result { Int, Long, String, Boolean, VoidToInt };
    Result result = Result::Int;
    const char* symbol = nullptr;
    const char* label = nullptr;
    std::vector<RuntimeArgument> parameters;
    const char* display = nullptr;
};

struct Builtin {
    Family family = Family::None;
    const char* result = nullptr;
    RuntimeCall runtime = {};

    bool fallback() const { return family == Family::ScalarMath || family == Family::MathFallback; }
};

const Builtin& builtin(const std::string& name);
}
