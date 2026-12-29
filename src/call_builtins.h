#pragma once

#include <string>

namespace call_resolution {
enum class Family {
    None, IO, Process, Network, Posix, SystemFile, Microthread, Parallel, DynamicLibrary,
    Simulation, Ode, ScalarMath, MathFallback
};

struct Builtin {
    Family family = Family::None;
    const char* result = nullptr;

    bool fallback() const { return family == Family::ScalarMath || family == Family::MathFallback; }
};

Builtin builtin(const std::string& name);
}
