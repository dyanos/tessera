# Embedding Tessera scripts

Build the optional engine and run both integration tests from the repository root with a configured CMake build directory.

```sh
cmake --build build --config Release --target check-script-engine
```

For deployment, build targets `tess` and `tess_engine`. Keep `Tessera.Engine.dll` or `Tessera.Engine.so`, `tess-script-worker` (with .exe on Windows), System.Native and their shared dependencies together in a trusted directory. The native runtime loads the engine on first use. The C header is [script_engine.h](../src/script_engine.h).

## Isolation policy

Each engine owns one session. The level is fixed at creation. The zero value and both no-argument constructors select Isolated. Invalid levels, missing workers and unavailable OS isolation fail creation. There is no fallback to Full.

| Tessera selector | C level | Execution | Host callbacks |
| --- | --- | --- | --- |
| `scriptIsolated()` | `TESS_ISOLATED` (0) | Separate worker | None |
| `scriptRestricted()` | `TESS_RESTRICTED` (1) | Separate worker | Explicitly registered safe functions |
| `scriptMemoryLimited()` | `TESS_MEMORY_LIMITED` (2) | Separate worker | Explicitly registered safe and sensitive functions |
| `scriptFull()` | `TESS_FULL` (3) | In-process LLVM JIT | Both classes, native code and ambient host privileges |

Full is for trusted code only. Runtime termination, memory faults and nontermination can affect the host. It uses the incremental REPL language, including its limitations on module imports and retained values. Compilation is serialized. Avoid reentry. The engine does not catch process termination.

The three worker modes implement a restricted Tessera dialect with the shared lexer and a small expression evaluator. They support decimal Int literals, parentheses, unary minus, + - * / %, val, var, assignment and Int functions with expression bodies or a single return. Separate statements with semicolons or newlines. Import, external, macros, native calls, pointer operations, strings, general control flow and arbitrary file access are unavailable. To use a script file, the host reads the source and passes it to exec. A rejected worker exec preserves the previous variable and function state. Host callback side effects cannot be undone.

Each worker receives source and scalar values through framed IPC. It receives no host callback addresses. The host checks each requested callback against its own registry. Treat arguments as untrusted, including for functions marked safe. Avoid exposing operations that execute commands, accept unchecked addresses, or return secrets. A callback can block or terminate the host and is outside the worker's resource limits.

Windows uses an AppContainer per engine with no requested capabilities, an inherited handle list and a one-process Job Object. Linux uses a worker with a cleared environment, closed unrelated descriptors, no new privileges and a seccomp syscall allowlist. Linux needs close_range, pidfd and seccomp on x86-64 or little-endian AArch64. Other platforms have no supported worker target. Worker limits include 256 MiB (process memory on Windows, address space on Linux), 10 seconds per IPC exchange, 100,000 operations and 256 callbacks per evaluation or exec. Source size is limited to 65,536 bytes in all modes. After transport failure, close and recreate the engine.

## Tessera

```scala
import std.script

def hostDouble(n: Int): Int = n * 2

def main(): Int {
    val isolated = newScriptEngine();
    if (!isolated.ready() || !isolated.exec("val attack = 14;")) {
        println(isolated.error());
        isolated.close();
        return 1;
    }
    println(isolated.evalInt("attack * 3"));
    isolated.close();

    val rules = newScriptEngineWith(scriptRestricted());
    if (!rules.ready() || !rules.bindSafe("twice", hostDouble)) {
        println(rules.error());
        rules.close();
        return 2;
    }
    println(rules.evalInt("twice(21)"));
    rules.close();
    return 0;
}
```

Use named top-level functions of type (Int) => Int with bindSafe or bindSensitive. Captured environments are unsupported. evalInt returns zero on failure. Check error() immediately to distinguish failure from a valid zero. Close every handle, including a failed creation, to release its diagnostic. Repeated close is harmless in the Tessera wrapper.

## C API

```c
#include "script_engine.h"
#include <stdio.h>

int main(void) {
    TessScriptEngine* e = tess_script_create();
    int32_t value = 0;
    int ok = e && tess_script_exec(e, "def damage(x: Int): Int = x * 2;")
               && tess_script_eval(e, "damage(21)", &value);
    if (!ok) fprintf(stderr, "%s\n", tess_script_error(e));
    tess_script_close(e);
    return ok && value == 42 ? 0 : 1;
}
```

Use tess_script_create_with for a specific level. A null return exposes a thread-local diagnostic via tess_script_error(NULL). Other operation results are 1 on success and 0 on failure. Copy diagnostic strings before the next operation or close. Bind a function via tess_script_bind or tess_script_bind_context with TESS_SAFE or TESS_SENSITIVE. Context pointers stay in the host. The caller owns callback code and context through engine close. Serialize access to each C handle, avoid reentry from callbacks, and close each pointer exactly once.

See [C integration checks](../tests/script_engine.cpp) and [Tessera integration checks](../tests/script_engine.t).
