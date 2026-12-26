# Grammar coverage

The checks apply to the native executable and the CMake selfhost drivers.
The independent bootstrap has its own subset. The index maps each named
production in [the grammar](grammar.md) to examples. A mapping covers a
production at least once. It cannot establish every combination of types,
operands, control flow, or generated code.

- [Lexical grammar, ownership and terminators](grammar-lexical.md)
- [Declarations and types](grammar-declarations.md)
- [Statements and expressions](grammar-expressions.md)
- [Macros](#macros)

From the repository root, with both executables built, run

```sh
python tests/check_grammar_coverage.py
python tests/run_selfhost_parity.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe --all --cli
```

The first command checks production names, fixture paths, reserved words
and operator spellings against the lexer. The second compares IR bytes on
success and diagnostics and artifact absence on failure. In
[tests/grammar](../tests/grammar), ordinary files run through both JITs
and must return zero with matching output. Files ending in `.parse.t`
require syntax acceptance only, and `.error.t` must be rejected. The
existing suites also include import fragments, checked through their
entry files. Tests of proof results use `tests/run_verify.ps1`.

## Macros

All paths in this table are relative to [tests](../tests).

| Productions | Fixtures |
|---|---|
| `macro-def`, `macro-rule`, `macro-call` | `macros/positive/d1_definition_order.t`, `macros/negative/d1_no_rules.t`, `macros/negative/d1_missing_arrow.t`, `macros/negative/d2_no_rule_matches.t` |
| `delimited`, `tt`, `matcher` | `grammar/macros/delimiters.t` exercises literal dollars, file names and delimiter variants. `macros/positive/d2_repetition.t` checks nested sequences and all three repetition counts. `grammar/macros/mismatched.error.t` rejects mismatched closing delimiters. |
| `fragment` | `macros/positive/d2_fragments.t` covers all nine fragment kinds. `macros/negative/d1_bad_follow.t`, `macros/negative/d1_unknown_fragment.t` |
| `macro-import`, `macro-attribute` | `macros/positive/p2_proc.t` imports procedures, invokes an attribute and derives a declaration. `macros/positive/serde.t`, `macros/negative/p4_unknown_derive.t` |
| `typed-def`, `typed-call` | `grammar/macros/typed.t`, `metaprogramming/T01.t`, `metaprogramming/T11.t`, `metaprogramming/T16a.t` |
| `typed-check`, `type-test`, `dimension` | `metaprogramming/T01.t`, `metaprogramming/T02.t`, `metaprogramming/T03.t`, `metaprogramming/T04.t` cover passing and failing checks. |
| `typed-yield` | `grammar/macros/typed.t`, `metaprogramming/T10.t`, `metaprogramming/T15.t` exercise conditional and default results, constant and runtime arguments. |

## Extended validation

Run the common-core suite with the compiler and its CMake stage 2 driver.
Use a matching LLVM toolchain for linking. On Windows, set LLVM_BIN to its
bin directory and put that directory on PATH.

```sh
python tests/run_full_validation.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe
```

The default run checks the grammar index, IR and diagnostic parity, CLI and
REPL behavior, generated combinations, declarations, and positive execution
expectations. The CI option `--quick` selects the index, parity smoke cases
and all 64 generated programs. The generator checks every pair across five
four-valued axes and every triple of seed, storage and transformation.
It checks the program output against an independently calculated value.
Use `--case` with the printed case name in `generate_grammar_cases.py` to
reproduce failures. It saves both the original and a simplified input.

`run_differential_tests.py --all` checks JIT execution at O0 and O2 plus
selected O2 executables. Use `--all --all-aot` for all positive executables.
Only the low byte of the exit code is recorded in the expectation files.
The cross-run comparison includes the full code and both output streams.
The loopback test binds a temporary local port. Leak assertions use the
existing exception list for tensor programs that terminate with errors.

### Bootstrap

On Windows, with Clang, llvm-as and the runtime import library available,
build and test the bootstrap separately from the CMake drivers.

```sh
python tests/build_bootstrap_stages.py x64/Release/tess.exe --output .worklog/stages
python tests/run_full_validation.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe --bootstrap .worklog/stages
```

The builder compiles selfhost/src/compiler.csec. This path shares runtime
declaration processing and LLVM helpers. Each compiler runs the subset
probe. The final two compilers must emit identical subset IR and identical
IR when compiling the compiler source. The Stage 1 output can differ.

The parity runner reports failures even if two stages agree on a wrong
result. JSON reports under .worklog/validation-reports distinguish rejected
inputs, unsupported features, invalid acceptance, invalid IR, execution
failures, and timeouts. A rejection checks for a diagnostic and no artifact.
A verified IR result only establishes acceptance by llvm-as. Ordinary grammar
fixtures additionally run with the native JIT and must return zero.
The stage comparison checks status, exit code and available artifact digest.
The bootstrap still has known failures, so this check is opt-in.

### Branch accounting

Use a Clang build with `-fprofile-instr-generate -fcoverage-mapping` on
the front end and the profile runtime linked. Place the native runtime next
to the instrumented executable. Use the corresponding llvm-profdata and
llvm-cov versions. Run from the same checkout used to compile the binary.

```sh
python tests/collect_branch_coverage.py path/to/tess .worklog/frontend.profdata
python tests/check_branch_coverage.py path/to/tess .worklog/frontend.profdata --report .worklog/branches.json
```

Alternatively pass `--coverage path/to/tess` to the full runner. Use
`--max-missed N` to enforce a ceiling for the same compiler version and
source revision. Each row records the condition location, missing direction
and source line. When both directions are missing, the condition was never
evaluated. Folded outcomes are excluded. An unvisited condition requires
review before it can be called unreachable. Syntax probes include invalid
inputs and do not measure semantic analysis, code generation or execution.
