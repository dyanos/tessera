# Tessera

Tessera is a tensor-first language for numerical computing, scientific modeling,
and data analysis. Its goal is to keep code close to the equations it implements
and let the compiler check assumptions about dimensions and data ownership.

**Tessera is experimental and under active development.** Syntax, library APIs,
and compiler behavior may change. The native C++17 compiler (`tess`) accepts
`.t` and legacy `.csec` files, generates LLVM IR, and can build a native
executable or run a program in memory with `--run`.

## A shape constraint you can read

Matrix multiplication requires the number of columns on the left to equal
the number of rows on the right. The shared axis `:_k` expresses that rule
in the function signature.

```ts
def multiply(
    a: &Tensor<Float, :_m, :_k>,
    b: &Tensor<Float, :_k, :_n>
): Tensor<Float, :_m, :_n> = a @ b
```

Both inputs are borrowed (`&`), so the caller can reuse them. For a 2 × 3
matrix and a 3 × 5 matrix, the compiler infers `Tensor<Float, 2, 5>`.
Change the second matrix to 4 × 5 and [the call fails to compile](tests/semantic_negative/tensor_shape_fixed_mismatch.csec).

## What Tessera checks

- **[Tensor dimensions](docs/named-runtime.md)** — When the compiler cannot
  establish that the two `:_k` sizes agree, the caller checks them at runtime
  before entering `multiply`. Named axes work on direct calls to
  non-overloaded top-level functions.
- **[Ownership and borrowing](docs/memory-model-design.md)** — By default,
  the compiler rejects use after a move (`<-`) and conflicting borrows, such
  as taking `&mut` while a shared borrow is live. `--no-strict-ownership`
  disables strict checking. Unsafe code and native calls need separate review.
- **[Function contracts](LANGUAGE_SPEC.md#12-contracts-and-static-verification-tess---verify)** —
  With Z3, `tess --verify` checks preconditions (`requires`), postconditions
  (`ensures`), and loop invariants. A [tensor shape contract](#verifying-tensor-shapes)
  can state `ensures extent(result, 0) == extent(a, 0)` so every returned matrix
  has as many rows as `a`. Ordinary contracts generate no runtime checks.
  Use `assert` when a condition must be checked during execution.

## Strengths and trade-offs

- **Readable equations.** The [Tiny GPT-2 example](examples/tiny_gpt/equations.csec)
  computes logits with `val logits = $F E^{\top}$;` and expresses the backward
  pass in the same notation. You can [export `math` blocks to LaTeX](docs/math_latex.md).
  The compiler accepts a subset of LaTeX mathematical notation.
- **Explicit data access.** A function signature shows whether it borrows a
  tensor, needs mutable access, or takes ownership. Writing that signature
  means deciding when to borrow, move, or clone a buffer. Compare the
  [working example](examples/strict_ownership_demo.csec) with the
  [rejected cases](examples/strict_ownership_errors.csec).
- **Fewer intermediate tensors.** The native compiler can fuse `(a + b) * 0.5`
  into one CPU loop or [OpenCL kernel](docs/gpu-kernels.md). GPU execution
  needs an FP64-capable device and transfers data on each call. For small
  inputs, copying data can cost more than the computation. Reductions such
  as `sum` still run on the CPU.

Explore the [physics simulations](examples/simulations.md), read the
[syntax guide](docs/syntax.md) or [grammar](docs/grammar.md), or jump to
[building the compiler](#build) and [running a program](#compiler-usage).

## What Is Implemented

- Lexer/parser, AST, semantic checks, and LLVM IR generation for the current
  Tessera syntax.
- **First-class tensors**: `Tensor<Elem, D1, D2, …>` shapes, `new` construction,
  `t[i, j]` element access/assignment (any-depth member-access l-values too),
  component-wise arithmetic with scalar broadcast, `@` matmul, `inner`/`outer`/
  `tensor` products, named `x`/`y`/`z`/`w` components, and Fortran-style sections.
  See [examples/feedforward_nn.csec](examples/feedforward_nn.csec).
- Arbitrary-precision `Nat`, scalar math, set helpers, and transformer-oriented
  tensor test fixtures.
- **Strict-by-default ownership**: Copy vs owned (affine) types, explicit `<-`
  move and `&`/`&mut` borrows, use-after-move / borrow / alias checking, `clone`,
  `free`, `box T`, and `Shared`/`Weak` reference counting. Scope-exit
  destruction currently drops `box`, tensors, and `Shared`/`Weak` automatically;
  a class instance made by `new` is freed with its only owning local (drop flags handle
  values moved on some paths); arrays/vectors are released with explicit `free`.
  `--no-strict-ownership` opts out.
- **Multiple return values** with tuple return types and destructuring
  (`a, b = f()`, `_` to ignore), and value `struct`s.
- **Enums and pattern matching**: algebraic data types (generic and recursive), `match` with
  nested patterns, guards and `|`, and an exhaustiveness check; built-in `Option<T>` /
  `Result<T, E>` with the `?` operator.
- **Interfaces** with dynamic dispatch and default methods, and interface-bounded templates
  (`template<typename T: Shape>`).
- Default and named arguments, `break`/`continue`, `for (x <- array)`, closures that outlive
  their frame, `&&`/`||`, and decimal literals that are `Double`.
- **Concurrency**: Erlang-style microthreads (`spawn`/`send`/`receive`, mailboxes,
  monitors, share-nothing captures), `go f(x)` and `async f(x)` / `await` with
  `Future<T>`, OS threads with mutexes/atomics/channels, and inter-task
  communication through pipes, shared memory (also across OS processes), and
  named mailboxes (mail senders/receivers). `async def` keeps the
  no-borrow-across-await rule.
- **Standard library** in `lib/std`, found by `import` (`std.microthread`,
  `std.thread`, `std.process`, `std.pipe`, `std.shared`, `std.mail`, `std.io`,
  [`std.tui`](docs/tui.md) (ANSI terminal controls, menus and progress bars),
  `std.dataframe` (Polars-style DataFrame/LazyFrame/expressions over Parquet and CSV),
  `std.math.natural`/`real`/`complex`, `std.symbolic`, `std.json`, `std.net`,
  `std.http` (HTTP(S) client, streaming, Server-Sent Events, HTML/URL helpers for
  crawlers), `std.openai` (OpenAI-compatible chat/streaming/tool calls/embeddings)). A library module enables
  compiler intrinsics with `[@Intrinsic] external def ...`.
- **Math**: arbitrary-precision `Nat` with division/powers/gcd/primality,
  built-in `Complex`/`Rational`/`Quaternion` value types, and a symbolic algebra
  engine (simplify, expand, differentiate, integrate, solve, LaTeX output).
- `text[i]` byte indexing of strings (a single load, vectorisable) and
  memory-mapped / chunked binary file input (`std.io`). See
  [examples/parallel_wc.csec](examples/parallel_wc.csec), a parallel `wc -l`
  that runs at about 92% of a C++ mmap+SIMD reference.
- Web access: see [examples/web_fetch.csec](examples/web_fetch.csec),
  [examples/web_crawler.csec](examples/web_crawler.csec) (concurrent same-site crawler),
  [examples/openai_chat.csec](examples/openai_chat.csec), and
  [examples/openai_web_agent.csec](examples/openai_web_agent.csec) (an LLM that browses
  through tool calls; works with OpenAI, Ollama, LM Studio, vLLM, ...).
- [FFT denoising](examples/simulations.md#fft-denoising) with a direct DFT fallback.
- [Physics simulations](examples/simulations.md) with inline LaTeX equations
  and size-dependent dispatch for coupled oscillators, Ising spins, orbital motion
  and cosmic structure growth.
- [Tiny GPT-2](examples/tiny_gpt/README.md) with trainable weights, causal
  attention, [forward and backward matrix equations](examples/tiny_gpt/equations.csec),
  row and column broadcasting and shape-specialized matrix multiplication.
- Tensor reductions along an axis, argmax/argmin and random fills; `std.random`
  (xoshiro256** generators) and `std.autodiff` (forward-mode automatic differentiation).
- `-g` emits debug information (functions and source lines; CodeView/PDB on Windows, DWARF
  elsewhere). The language server in `editors/openidea-tessera/crates/tessera-lsp` reports
  compiler diagnostics and offers hover, completion, go-to-definition, references and rename.
- Native runtime support for printing, input, math functions, sockets, POSIX-like
  file/process helpers, parallel helpers, and dynamic library interop.
- `[@DllImport("library", "symbol")] external def ...` for native symbol imports.
- `loadLibrary`, `getSymbol`, `closeLibrary`, `callNative*`, and
  `callNativeDouble*` for runtime dynamic library calls.
- `--emit-exe` (default), `--emit-ir`, `--emit-obj`, `--run`/`--run-ir` output
  modes, plus `--static` to embed the application runtime. Linked shared libraries retain their own dependencies.

## Requirements

Common requirements:

- CMake 3.16 or newer.
- A C++17 compiler.
- LLVM development files and CMake package files. LLVM 18 through 23 are
  supported. `src/llvm_compat.h` picks the right API for each release, and the
  code builds without deprecation warnings against LLVM 23.
- LLVM's native target backend. Install the matching command line tools
  for IR validation and tests that call `llvm-as`, `llc` or `llvm-objdump`.
- A native C++ linker driver, usually `c++`, `clang++`, or `g++`.

Optional requirements:

- Ninja, for faster CMake builds.
- OpenMP runtime/development package, used when available by the native parallel
  runtime.
- libedit/readline-compatible development package when required by the installed
  LLVM package. Some LLVM builds link `LLVMSupport` against editline.

### Linux Packages

Ubuntu/Debian example:

```sh
sudo apt update
sudo apt install build-essential cmake ninja-build llvm-dev clang lld
sudo apt install libomp-dev libedit-dev
```

Fedora example:

```sh
sudo dnf install gcc-c++ cmake ninja-build llvm-devel clang lld
sudo dnf install libomp-devel libedit-devel
```

Arch Linux example:

```sh
sudo pacman -S base-devel cmake ninja llvm clang lld openmp libedit
```

Package names vary by distribution. The important pieces are the LLVM CMake
package (`LLVMConfig.cmake`), LLVM libraries and headers, and the native backend.

### macOS Packages

Homebrew example:

```sh
brew install cmake ninja llvm libomp libedit
```

Homebrew LLVM may be outside the default search path. Set `LLVM_DIR` for
CMake and add the matching LLVM bin directory to `PATH` for the tests.

## Build

Recommended CMake build:

```sh
cmake -S . -B build -G Ninja
cmake --build build
```

If LLVM was installed in a non-default prefix, point CMake at LLVM explicitly:

```sh
cmake -S . -B build -G Ninja -DLLVM_DIR=/path/to/llvm/lib/cmake/llvm
cmake --build build
```

Common macOS/Homebrew command:

```sh
cmake -S . -B build -G Ninja -DLLVM_DIR="$(brew --prefix llvm)/lib/cmake/llvm"
cmake --build build
```

On Windows, a prebuilt LLVM that uses the DLL C runtime (`/MD`, e.g. conda-forge
`llvmdev`) needs a Release build with `-DCSEC_RELEASE_DLL_CRT=ON`:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCSEC_RELEASE_DLL_CRT=ON ^
      "-DCMAKE_PREFIX_PATH=%CONDA_PREFIX%\Library" "-DLLVM_DIR=%CONDA_PREFIX%\Library\lib\cmake\llvm" ^
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --target tess-selfhost-stage2 --parallel 4
```

The `csec++.sln` solution uses the same CMake targets through Ninja. Open it
with the C++ build tools installed and CMake and Ninja on PATH, or run
`msbuild csec++.sln /p:Configuration=Release /p:Platform=x64`. It uses
`LLVM_BIN` or the active conda environment to locate LLVM. Set the MSBuild
properties `TesseraLLVMRoot`, `TesseraCMakeArgs`, or `TesseraBuildDir` to
override the prefix, pass additional CMake options, or select a build tree.
MSVC builds precompile the shared LLVM headers for `tess_passes`. Configure
with `-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON` to build without them.
Use `x64/Release/tess.exe` in place of the old solution's `csec++.exe`.
Keep System.Native and System.Compiler from the same build beside the driver.
The JIT needs the new `csec_swap_command_line_args` export to restore the
parent program's arguments after a nested run. Rebuild the stage2 target
and replace both libraries with the drivers when upgrading. Keep
`System.Compiler.res` beside the Windows import libraries so that
new self-hosted compilers also accept UTF-8 file and macro cache paths.
The standalone `build_runtime.bat` builds only the x64 Debug runtime.

MSVC Release builds use CMake's optimization flags. Pass
`-DCSEC_COMPILER_IPO=ON` to opt into whole-program optimization, which
increases the cost of relinking. Other toolchains retain their default of ON.

Microthreads (`std.microthread`, `go`/`async`) work on Windows (fibers), Linux,
and macOS. On x86-64 and arm64 (including Apple Silicon) they use a small
assembly context switch rather than the deprecated `ucontext` API.

### Linux and macOS with conda-forge LLVM

This is the setup the continuous-integration jobs (`.github/workflows/ci.yml`, Ubuntu x86-64 and
macOS arm64) use, and it needs no root access:

```sh
conda create -n tessera -c conda-forge "llvmdev=18.*" zlib zstd libxml2 cmake ninja
conda activate tessera
sh scripts/fetch_z3.sh                  # optional: Z3 for `tess --verify` and std.logic
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DLLVM_DIR="$CONDA_PREFIX/lib/cmake/llvm" -DCMAKE_PREFIX_PATH="$CONDA_PREFIX"
cmake --build build
sh tests/run_suite.sh Debug/tess      # fixtures, --verify diagnostics, self-host
```

Packaged LLVMs on Linux and macOS (conda-forge, Homebrew, apt) are built to be used through their
shared `libLLVM`; CMake detects that (`LLVM_LINK_LLVM_DYLIB`) and links it instead of the static
component libraries (`-DCSEC_LLVM_SHARED=ON/OFF` overrides). It also compiles tess with `NDEBUG`
when LLVM was built without assertions, because some LLVM classes change layout with `NDEBUG`.

### Build and regression checks

Configure Ninja with `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON` and run the
following commands from the repository root.

```sh
cmake --build build --target check-components check-script-engine --parallel 2
python tests/check_build_sources.py --compile-commands build/compile_commands.json
python tests/runtime_api.py --library Debug/libSystem.Native.so --compiler Debug/tess
```

On macOS, use `Debug/libSystem.Native.dylib` and `Debug/tess`. For a Windows
Release build, use `x64/Release/System.Native.dll` and `x64/Release/tess.exe`.
The matching compiler executes the LLVM modules generated by the runtime.
The [runtime API inventory](docs/runtime-api.md) describes buffer ownership
and library compatibility. See the [benchmark guide](docs/compiler-benchmarks.md),
[branch coverage instructions](docs/branch-coverage.md#reproduce) and
[refactoring results](docs/refactoring-results.md) for measurements and migration notes.

Pushes normally run the Unix suite and quick comparison. Include `[full validation]` in the head commit message to request
the same four-stage validation on Windows, Linux and macOS as a pull request.

### Z3 (`tess --verify`, `std.logic`)

Z3 is optional. By default tess links the shared library (`libz3.dll`, `libz3.so`, `libz3.dylib`):
`scripts/fetch_z3.ps1` (Windows, SHA-256 checked) or `scripts/fetch_z3.sh` (Linux, macOS) downloads
the official release into `deps/z3`, and CMake copies `libz3.dll` next to `tess.exe`. To link Z3
statically instead, so that neither tess nor the runtime needs the shared library, build the static
library from source and select it:

```sh
sh scripts/build_z3_static.sh                       # Linux, macOS -> deps/z3-static
powershell -File scripts\build_z3_static.ps1 -Config Debug   # Windows, from a VS developer prompt
cmake -S . -B build -G Ninja -DCSEC_Z3_LINK=STATIC ...
```

On Windows the static library must use the same C runtime as tess: `-Config Debug` for a Debug
build, `-Config Release` (add `-DllCrt` with `-DCSEC_RELEASE_DLL_CRT=ON`) for a Release build.

The build produces:

- `tess`: compiler executable.
- `csec_native_runtime` builds `System.Native`, the runtime beside the compiler.
- `tess_bootstrap_passes` builds `System.Compiler`, the shared compiler passes
  used by the Tessera driver and by its JIT-compiled form.

### Editor support

- VS Code: `editors/vscode-tessera` (TextMate grammar).
- OpenIDEA: `editors/openidea-tessera` (plugin plus the `tessera-lsp` language server: hover,
  completion, snippets, go-to-definition, outline, diagnostics).
- Vim / Neovim: `editors/vim-tessera` (syntax, indentation, filetype settings).

## Compiler Usage

From the build output directory:

```sh
./tess --syntax-only ../tests/positive/00_smoke/001_minimal_main.csec
./tess --emit-ir ../tests/native/003_posix_dynamic_symbol_default.csec -o out.ll
./tess --emit-obj ../tests/native/003_posix_dynamic_symbol_default.csec -o out.o
./tess --emit-exe ../tests/native/003_posix_dynamic_symbol_default.csec -o out
./out
```

### Verifying tensor shapes

From the repository root, run these examples with a Z3-enabled `tess` on your `PATH`.

```sh
tess --verify --verify-stats examples/tensor_shape_contracts.csec
tess --verify --experimental-verify-shapes examples/tensor_shape_reshape.csec
```

The [matrix product](examples/tensor_shape_contracts.csec) checks that the inner
dimensions agree and that each output axis comes from the correct input.
Change `product(3, 3)` to `product(3, 4)` to see a precondition violation.
`--verify-stats` reports type checking, verification and solver times.

The [reshape example](examples/tensor_shape_reshape.csec) needs the experimental
flag because it multiplies two unknown axis lengths. Without the flag, verification
reports an inconclusive result and exits with status 1. Shape proofs cover dimensions
only. Compiled programs keep their runtime dimension checks.

See the [supported operations](LANGUAGE_SPEC.md#1211-tensor-shape-contracts)
and [benchmark results in Korean](docs/tensor-shape-verification-plan.md).

### Selfhost and interactive use

Build the Tessera driver with `cmake --build build --config Release --target tess-selfhost`.
It accepts the same command line as `tess`. The [Tessera driver](selfhost/src/bootstrap.csec)
selects and sequences the individual compiler passes. The native executable
is needed to build the first stage. See [selfhost](selfhost/README.md) for
runtime dependencies and the four-stage bootstrap check.

Start an incremental JIT session with `tess --repl` or `tess-selfhost --repl`.
For embedding, see [ScriptEngine isolation and host callbacks](docs/script-engine.md).
Invoking either driver without a file still prompts for an input path.

```text
tess> var n = 5
tess> def plus(x: Int): Int = n + x
tess> n = 7
tess> plus(3)
10
tess> :quit
```

Enter a bare expression to print its value. A trailing semicolon suppresses
automatic printing. Open delimiters continue an input across lines. Use
`:history` to list inputs, `:reset` to release the compiled cells and clear
bindings, and `:quit` or EOF to leave. History lasts until exit.
Each cell has its own JIT module. Earlier declarations are checked again but
their initializers and other statements do not run again. Keep initialized
scalar and String bindings and ordinary functions across cells. Compile files
for imports, aggregate bindings, and other module-level declarations.
The JIT runs in the compiler process, so a runtime abort ends the session.

### Running a source file directly

`--run` compiles the program in memory with LLVM's JIT and runs it, without writing an
executable. Arguments after `--` go to the program, and `tess` exits with the program's
exit status. If no JIT target is available it falls back to the LLVM interpreter.

```sh
tess --run script.t -- arg1 arg2
tess --run -O2 script.t            # the -O level applies to --run too
```

A first line starting with `#!` is ignored, so on macOS and Linux a source file can be
run as a script:

```sh
#!/usr/bin/env -S tess --run
def main(): Int {
    println("hello");
    return 0;
}
```

On Windows, associate the extension once (in an administrator `cmd`):

```bat
assoc .t=TesseraScript
ftype TesseraScript="C:\path\to\tess.exe" --run "%1" -- %*
```

### Hot reload a function on Windows x64

Use a Tessera build with the native LLVM target and Microsoft `link.exe`:

```powershell
tess --run --hot-reload --hot-entry=tick app.t
```

```tessera
def tick(count: Int): Int = count + 1

def main(): Int {
    var count: Int = 0;
    while (readLine() == "tick") {
        count = tick(count);
        println(count);
    }
    return 0;
}
```

Enter `tick` twice to see `1` and `2`. Change `count + 1` to `count + 10` and
save. The compiler builds a new DLL in the background. Once the candidate is ready,
the next `tick` prints `12` and the session reports the applied generation. Enter
`quit` to exit.

The hot entry uses one `Int` argument and returns `Int`. Tessera runs it on the
thread that started `main`, with `-O0`. It can call synchronous helpers that
operate on scalar values. Stateful code and native calls can run in `main`.
A compile or link failure keeps the last working DLL active. Restart the program
after changing the entry signature, startup code, shared helpers, or import
resolution. The command passes arguments after `--` to the running program.

### Optimization

Pass `-O0`, `-O1`, `-O2`, `-O3` (or `-O` for `-O2`) to control optimization of the
emitted output. `-O1`/`-O2`/`-O3` run LLVM's per-module optimization pipeline
(mem2reg, inlining, GVN, DCE, loop optimizations, ...); `-O0` emits unoptimized IR;
with no flag the compiler only promotes stack slots to registers (mem2reg). The
level applies to `--emit-ir`/`--emit-obj`/`--emit-exe`, to `--run`, and to code run
from emitted output (e.g. `--run-ir`).

```sh
./tess --emit-exe program.csec -O2 -o program   # optimized native executable
./tess --emit-ir  program.csec -O3 -o program.ll # inspect optimized IR
./tess --emit-exe program.csec -O3 -march=native -o program  # use this CPU's vector ISA
```

Modules are generated for the host target triple and data layout. The default CPU
is the portable baseline (SSE2 on x86-64); `-march=native` targets the build
machine's CPU (e.g. AVX2/AVX-512).

### Standard Library Path

`import std.io` resolves to `lib/std/io.t`, or `lib/std/io.csec` when there is no
`.t` file. The compiler looks in the
importing file's directory and the working directory, then in the
standard-library roots: directories given with `--lib-path <dir>`, entries of
`TESS_LIB_PATH` (and the older `CSEC_LIB_PATH`), and `lib/` next to the runtime library (or up to two parent
directories, so a build in `x64/Debug` finds the repository `lib/`). See
`LANGUAGE_SPEC.md`.

`--emit-obj` and `--emit-exe` use the native target in the LLVM library
linked into Tessera. They no longer run `llc` or `clang` to create object
files. To choose an external LLVM toolchain, emit IR and run the tool
explicitly. For example, on macOS with Homebrew:

```sh
export PATH="$(brew --prefix llvm)/bin:$PATH"
Debug/tess --emit-ir tests/positive/00_smoke/002_basic_functions.csec -o example.ll
llc -relocation-model=pic -filetype=obj example.ll -o example.o
```

Standard runtime APIs are provided through a C#-style native system assembly.
The build emits `System.Native.dll` on Windows, `libSystem.Native.dylib` on
macOS, or `System.Native.so` on Linux. Programs that use built-in runtime APIs
automatically link `System.Native`; `[@DllImport("System.Native", "...")]` also
resolves to the platform library extension.

`--emit-exe` compiles the program and links any required `System.*` libraries.
Override the native linker driver with `CXX` when needed:

```sh
export CXX=clang++
./tess --emit-exe program.csec -o program
```

Additional native libraries and search paths can be passed through:

```sh
./tess --emit-exe program.csec -o program \
  --link-path /usr/local/lib \
  --link-lib m
```

For dynamic library interop:

```ts
[@DllImport("libm.so", "cos")]
external def nativeCos(value: Double): Double;

def main(): Int {
    val imported: Double = nativeCos(0.0);

    val handle: Long = loadLibrary("libm.so.6");
    val symbol: Long = getSymbol(handle, "cos");
    val value: Double = callNativeDouble1(symbol, 0.0);
    closeLibrary(handle);
    return 0;
}
```

On macOS, use `.dylib` names such as `libm.dylib`. On Linux, use `.so` names such
as `libm.so.6`. Passing `0` to `getSymbol` searches the default process symbol
scope on POSIX platforms.

`nativeCos` is the Tessera name used at the call site. The actual C symbol
is the second `DllImport` argument, `"cos"`. Avoid declaring the Tessera
function itself as `cos`, because `cos(...)` is already a built-in scalar math
helper and will normally resolve through the native runtime math path.

## Games and immediate-mode GUI

The optional [raylib and raygui bindings](native/game/README.md) provide
window management, input, 2D drawing, basic 3D, widgets and sound.
See [Orbit Catch](examples/orbit_catch.t) for a playable example.

## Parallel API Surface

`pmap` accepts an optional backend policy:

```ts
val ys = pmap(openmp, x <- xs) {
    x * x;
};
```

Supported policy names are `cpu`, `simd`, `openmp`, and `gpu`. `openmp` lowers
capture-free `pmap` bodies to an outlined callback and executes it through the
native parallel runtime. `simd` and `gpu` are accepted as policy names, but full
SIMD/GPU lowering remains backend work.

Runtime parallel configuration helpers:

```ts
val n = parallelThreads();
setParallelThreads(8);
val hasOpenMp = parallelBackendAvailable("openmp");
val gpuReady = parallelBackendAvailable("tensor-gpu");
```

`parallelBackendAvailable` answers whether a backend is plausible on the current
platform. `parallelBackendImplemented` answers whether this compiler/runtime path
is wired today. The native compiler supports [FP64 tensor kernels](docs/gpu-kernels.md)
on OpenCL GPUs through automatic fusion, tiled matrix products and explicit
`gpuKernel` lambdas. Array `pmap(gpu, ...)` still runs on the CPU.

Reduction can name its accumulator explicitly through `preduce`:

```ts
val total = preduce(simd, acc, x <- xs, 0) {
    acc + x;
};
```

`preduce(cpu, ...)` lowers to the normal deterministic reduction loop.
`preduce(simd, ...)` emits vectorization metadata. `preduce(openmp, ...)` and
`preduce(gpu, ...)` are reserved until real parallel reduction lowering exists.

## Design Direction

The longer-term goal is to let the same numerical model run efficiently
across CPU, SIMD, OpenMP, and GPU targets. That includes extending support
for scans and stencils and using optimized libraries such as BLAS and LAPACK
where appropriate. Backend coverage varies by operation today.

The [memory model](docs/memory-model-design.md) distinguishes implemented
ownership rules from planned work. The [earlier proposal](docs/memory-management.md)
is retained for historical context.
