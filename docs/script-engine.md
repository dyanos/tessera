# Embedding Tessera scripts

Build the optional engine and run both integration tests from the repository root with a configured CMake build directory.

```sh
cmake --build build --config Release --target check-script-engine
```

For deployment, build targets `tess` and `tess_engine`. On Windows and Linux keep `Tessera.Engine.dll` or `Tessera.Engine.so`, `tess-script-worker` (with .exe on Windows), System.Native and their shared dependencies together in a trusted directory. The native runtime loads the engine on first use. The C header is [script_engine.h](../src/script_engine.h).

## Isolation policy

Each engine owns one session. The level is fixed at creation. The zero value and both no-argument constructors select Isolated. Invalid levels, missing workers and unavailable OS isolation fail creation. There is no fallback to Full.

| Tessera selector | C level | Execution | Host callbacks |
| --- | --- | --- | --- |
| `scriptIsolated()` | `TESS_ISOLATED` (0) | Separate worker | None |
| `scriptRestricted()` | `TESS_RESTRICTED` (1) | Separate worker | Explicitly registered safe functions |
| `scriptMemoryLimited()` | `TESS_MEMORY_LIMITED` (2) | Separate worker | Explicitly registered safe and sensitive functions |
| `scriptFull()` | `TESS_FULL` (3) | In-process LLVM JIT | Both classes, native code and ambient host privileges |

Full is for trusted code only. Runtime termination, memory faults and nontermination can affect the host. It uses the incremental REPL language, including its limitations on module imports and retained values. Compilation is serialized. Avoid reentry. The engine does not catch process termination.

The three worker modes implement a restricted Tessera dialect with the shared lexer and a small expression evaluator. They support Int, Float (1.5f), Double (1.5), Boolean and String values, parentheses, unary minus, arithmetic, integer remainder, string concatenation, val, var, assignment, calls and functions with expression bodies or a single return. Use matching types for operands and arguments. Separate statements with semicolons or newlines. Imports, external declarations, macros, pointer operations, general control flow and arbitrary file access are unavailable. The host can read a file and pass its source to exec. A rejected worker exec preserves the previous variable and function state. Host callback side effects cannot be undone.

Each worker receives source and scalar values through framed IPC. It receives no host callback addresses. The host checks each requested callback against its own registry. Treat arguments as untrusted, including for functions marked safe. Avoid exposing operations that execute commands, accept unchecked addresses, or return secrets. A callback can block or terminate the host and is outside the worker's resource limits.

Windows uses an AppContainer per engine with no requested capabilities, an inherited handle list and a one-process Job Object. Linux uses a worker with a cleared environment, closed unrelated descriptors, no new privileges and a seccomp syscall allowlist. Linux needs close_range, pidfd and seccomp on x86-64 or little-endian AArch64. macOS uses the signed XPC service described below. Worker limits include 256 MiB (process memory on Windows, address space on Linux, sampled physical footprint on macOS), 10 seconds per IPC exchange, 100,000 operations and 256 callbacks per evaluation or exec. Source size is limited to 65,536 bytes in all modes. After transport failure, close and recreate the engine.

## macOS

Keep `Tessera.Engine.dylib`, `libSystem.Native.dylib` and the intact `TesseraScript.app` bundle together. The build signs the embedded `Contents/XPCServices/Worker.xpc` first, then the launcher. The default identity `-` is for local ad hoc signing. For distribution configure `TESS_SCRIPT_SIGN_IDENTITY` with the signing identity and complete the normal signing and notarization of the host package. Use a trusted installation directory.

Each isolated engine starts an independent launcher so CLI programs and library clients can use an [embedded XPC service](https://developer.apple.com/documentation/xpc). The launcher transfers a socket descriptor to its private worker. Only the worker reads script input. It requires the App Sandbox entitlement, requests no network, user file or JIT entitlements, and monitors its physical memory footprint every 50 ms. This watchdog can overshoot the threshold. An invalid service, missing entitlement, or host policy that prevents launching the helper causes creation to fail. A sandboxed parent app that prohibits this launch arrangement needs a compatible deployment configuration.

Full uses the host's existing LLVM MCJIT memory manager. The launcher and worker never request JIT permission. Hosts enforcing Hardened Runtime must independently verify their LLVM build and [Apple JIT restrictions](https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon). An entitlement alone does not make MCJIT compatible.

On a Mac run `cmake --build build --target check-script-engine` followed by `python3 tests/check_script_macos.py Debug` (replace Debug with the configured output directory). The second test checks the signature, the exact worker entitlement, a relocated engine, a missing bundle and a re-signed service without sandbox permission.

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

Use named top-level functions of type (Int) => Int with bindSafe or bindSensitive. Check error() immediately after evaluation to distinguish failure from zero, false or an empty string. Close every handle, including a failed creation, to release its diagnostic. Repeated close is harmless in the Tessera wrapper.

## Typed host data

Restricted, MemoryLimited and Full accept the same explicit bindings. Isolated can evaluate scalar expressions but denies host bindings. The access argument is `scriptSafe()` or `scriptSensitive()`. Typed callbacks accept named functions and reference-counted closures returned by a factory. The engine retains such closures until close. Stack captures are rejected.

| Tessera methods | Supported values |
| --- | --- |
| bindInt2, bindFloat2, bindDouble2 | Two arguments and a result of the corresponding type |
| bindString, bindBoolean | One argument and a result of the corresponding type |
| bindIntGetter, bindIntAction | () => Int and (Int) => Unit |
| bindIntValue, bindFloatValue, bindDoubleValue, bindBooleanValue, bindStringValue | Read-only scalar snapshot |
| evalInt, evalFloat, evalDouble, evalBoolean, evalString | Scalar result of the requested type |

Derive a binder for a nonempty, flat struct with explicitly typed scalar fields in the **host** program.

```scala
import std.script;
import macro std.script_bind;

[@Derive(ScriptStruct)]
struct Position(x: Float, y: Float) {}

def main(): Int {
    val engine = newScriptEngineWith(scriptRestricted());
    val p = new Position(1.5f, 2.5f);
    if (!bindPosition(&engine, "pos", &p, scriptSafe())) {
        println(engine.error());
        engine.close();
        return 1;
    }
    println(engine.evalFloat("pos.x + pos.y"));
    engine.close();
    return 0;
}
```

The generated function copies each field in declaration order. Close the session if setup fails since earlier registrations can remain. For a live class, expose a host interface and return closures capturing the interface by value. The [Tessera integration test](../tests/script_engine.t) binds `avatar.hp` for reads, `avatar.hp=` for writes and `avatar.damage` for calls. The script can execute `avatar.hp = 50; avatar.damage(8);` and the host sees 42. Register only the operations the script needs.

The engine translates member access into calls at token level. Use simple assignments as standalone statements. Reserve the binding names and the `tessHost` prefix in script code. Class members require explicit registration. Worker modes send registered names and scalar values over IPC. Only Full supports nested paths and object references, even when a binding is marked safe.

### Full mode only

Derive ScriptStruct on each nested type. For example, given the Position declaration above, the following host declaration generates `bindSpawn`. A successful call to `bindSpawn(&engine, "spawn", &spawn, scriptSafe())` makes `spawn.position.x` available in the script. The generated binder checks `engine.isFull()` before publishing any field of a nested struct.

```scala
[@Derive(ScriptStruct)]
struct Spawn(rank: Int, position: Position) {}
```

In C, use a TessField with type `r` and a pointer to a TessRecord in `value.record` inside `tess_script_bind_struct`. The engine copies the leaves. Paths can also be registered directly. Limits are 16 components after the root, 128 bytes for the generated symbol and 256 leaves per C registration. Snapshots expose fields by path and do not transfer record memory.

In Full, `tess_script_bind_object` with a non-null object also binds the root name as a reference. Use the signature tag `o` for arguments or results and access `TessValue.o`. For example, a function registered with `oo` can take and return `player` in `val saved = identityOf(player);`. Resolve the ID with `tess_script_object_ptr(engine, id)` while the host object is alive. The lookup returns null for unknown IDs and application-managed IDs. Only the original registered path has member syntax.

Tessera hosts can use `bindObjectValue("hero", 42, scriptSafe())` with a positive application-managed ID, `bindObject` with a (Long) => Long callback, `bindObjectInt` with a (Long) => Int callback, and `evalObject` to retrieve the ID. Keep the host mapping alive until close. The JIT uses Long for references and checks IDs against the session registry at callback and evaluation boundaries. IDs can be computed in trusted scripts and are not access credentials. The worker protocol does not accept object IDs as a value type.

## Typed C API

Use `tess_script_bind_typed` for up to 32 arguments. The signature starts with the result followed by each parameter. Tags are `i` Int, `f` Float, `d` Double, `b` Boolean (0 or 1), `s` NUL-terminated String and `v` Unit (result only). For example, `visfb` takes Int, String, Float and Boolean and returns Unit. A callback returns 1 on success and sets the matching TessValue result. Unit is preset. Returning 0 fails the operation. Full can continue executing compiled code with a default result after a callback failure. Check the operation status before reusing state.

Use `tess_script_bind_value` for one scalar, `tess_script_bind_struct` for an array of named TessField snapshots and `tess_script_bind_object` for an object pointer and an array of TessMember descriptors. Each group accepts 1–256 entries. Each object callback receives the same host pointer. The [C API integration test](../tests/script_engine.cpp) shows per-member permissions and mutation. Keep callback code and object storage alive through close. String arguments are borrowed during the call. Return stable string storage that the engine can copy immediately after the callback. Copy the String from `tess_script_eval_value` before the next evaluation or close.

Worker requests allow 256 callbacks and 100,000 instructions. Each encoded callback frame must fit in 65,536 bytes. Strings are limited to 65,520 bytes and cumulative string processing to 4 MiB per request.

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
