# Tessera selfhost

## Build and run

From the repository root, configure CMake as described in the [build guide](../README.md).
Use the LLVM tools matching the configured LLVM libraries. On Windows, put
the LLVM bin directory on `PATH` and set `LLVM_BIN` to the same directory.

```sh
cmake --build build --config Release --target tess-selfhost-stage2
```

CMake builds `tess`, `tess-selfhost` and `tess-selfhost-stage2` in order. Each
compiler builds the next driver. Both selfhost targets use [the same source](src/compiler.csec)
as the four-stage bootstrap. Run a stage with `System.Native`, `System.Compiler`
and configured dynamic dependencies beside it. Object emission uses the LLVM
library linked into the compiler. Building an executable also requires the
system linker and platform link libraries. On Windows, keep `System.Native.lib`,
`System.Compiler.lib` and `System.Compiler.res` with the driver. The resource
carries the UTF-8 manifest to the next stage, including its macro compiler.

`--static` embeds the program runtime. An explicitly linked shared library
still needs its dependencies. For example a compiler built with `--static`
uses `System.Compiler`, which requires a shared `System.Native` to run
compiled programs. The linker places those libraries next to the driver.
It searches explicit `--link-path` directories first, then the compiler
directory, then the output directory. Copy errors fail the build.

[The Tessera entry point](src/bootstrap.csec) handles mode selection, orders
the passes and stops on an error. It calls [the pass interface](compiler_bridge.cpp)
for option parsing, imports, macro processing, lexing, parsing, lowering,
type checking, verification, LLVM generation, optimization, linking and
execution. `System.Compiler` links the shared `tess_passes` implementations.
Only the native CLI uses [the C++ driver](../src/compiler_driver.cpp).
A selfhost stage can compile, run and rebuild itself without `tess` on `PATH`.

When embedding the pass interface, keep a request on one thread. A negative
`tess_pass_begin` result starts the request. Run the selected passes, then
call `tess_pass_end` once with the result, including when a pass fails.
A nonnegative begin result is already the final status. The
[session tests](../tests/compiler_session.py) cover failed requests followed
by successful ones, concurrent IR emission and nested execution.

```sh
tess-selfhost --run -O2 program.t -- arg
tess-selfhost --emit-exe program.t -o program
tess-selfhost --repl
tess-selfhost program.t program.ll llvm -O2
python tests/run_selfhost_parity.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe --all --cli
```

The parity runner compares emitted IR byte for byte, compares diagnostics for
rejected files, and runs representative programs. Use `--static` in place of
`--cli` to also compile and run a statically linked example with each driver.

`program.t program.ll llvm` selects the same compilation passes as
`--emit-ir program.t -o program.ll` and suppresses progress output.
Starting without a file prompts for a path. Use `--repl` for an
[interactive session](../README.md#selfhost-and-interactive-use).

## Sources and inspection modes

The editable implementation is split under `selfhost/src`:

- `src/lexer.csec`: token kinds, lexical scanning and token access helpers.
- `src/parser.csec`: parse validation, declaration/statement walking, AST,
  symbol, and type summaries.
- `src/ir_text.csec` handles textual IR and the C execution source.
- `src/llvm_values.csec` resolves values, storage and call arguments.
- `src/llvm_expressions.csec` lowers scalar expressions and assignments.
- `src/llvm_references.csec` lowers tensors, arrays and managed references.
- `src/llvm_control.csec` handles branches, loops and typed function bodies.
- `src/ir_generator.csec` emits functions, globals and complete modules.
- `src/driver.csec`: inspection mode dispatch and file output.
- `src/bootstrap.csec`: CLI entry point and pass control.
- `src/compiler.csec`: import-based entry point that pulls the split compiler
  sources together.

`csec_compiler.csec` is a generated aggregate kept for bootstrap compatibility.
Use `src/compiler.csec` as the split-source entry point for both compilers.
Regenerate the aggregate with:

```sh
powershell -NoProfile -ExecutionPolicy Bypass -File selfhost/assemble_selfhost.ps1
```

The assembler takes its source order from the imports in `src/compiler.csec`.
Keep one local import per line. The generated file uses UTF-8 and LF on every
platform. To restore split sources from a generated file, use `-SplitExisting`.
This replaces the imported sources and the entry file.

Run `python tests/check_selfhost_sources.py` to check the aggregate and compare
native pass order with the self-hosted driver through the System.Compiler bridge.
Pass the native and stage2 executable paths as two arguments to compare diagnostics,
exit codes and IR output as well.

The positional `ast` and `symbols` modes run the shared syntax passes from
Tessera before producing source summaries. They preserve declarations before
constant folding. The AST summary shows grouping for built-in operators,
macro invocations and LaTeX expressions. It abbreviates long expressions
and large bodies. It does not serialize the full typed AST.
The positional `tokens` and `tokenlen` modes inspect token streams. The `ir`
and `c` modes provide textual IR or C output for a subset of the language.
Use `--syntax-only` for full parsing and `--emit-ir` or positional `llvm`
for executable LLVM IR.

## Bootstrap verification

```sh
python tests/build_bootstrap_stages.py x64/Release/tess.exe --output .worklog/stages
python tests/run_full_validation.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe --bootstrap .worklog/stages --strict
```

On Unix use the corresponding paths, for example `Debug/tess` and
`Debug/tess-selfhost-stage2`. Stage 1 is built by the native compiler.
Each later stage is built by the previous one. The builder checks for
the individual pass calls in emitted compiler IR, runs a small program
at every stage and compares both the compiler and program IR across all
four stages. See [grammar coverage](../docs/grammar-coverage.md) for the
per-input execution and diagnostic checks. Add `--require-verifier` for a
build with Z3.

The CMake drivers also share the native [tensor shape verifier](../LANGUAGE_SPEC.md#1211-tensor-shape-contracts).
Run `python -B tests/verify_tensor_shapes.py x64/Release/tess-selfhost-stage2.exe`
to check both default and experimental shape rules on the second stage.
See the [test groups](../tests/README.md#tensor-shape-verification) for narrower checks.

When the output directory is outside the project or more than two levels
below the project root, the stage builder copies `lib/std` beside the stages.
The runners select this copy so that `std.memory` resolves within the
compiler's trusted library paths. Keep this directory with the stages if
you move them. Avoid setting `TESS_LIB_PATH` or `CSEC_LIB_PATH` to another
installation when testing memory grants.

On Windows, `verify_selfhost.ps1` checks both the assembled and import-based
sources. `verify_bootstrap.ps1` also checks inspection output, links the
second stage with Clang and runs the declaration suite against both stages.
The scripts keep their IR, ASTs and executables under
`.worklog/validation/selfhost` and `.worklog/validation/bootstrap` respectively.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File selfhost/verify_bootstrap.ps1 -Compiler x64/Release/tess.exe
```
