# Grammar coverage

The native executable, CMake selfhost drivers and four bootstrap stages
use the same grammar suite. The index maps each named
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
python tests/run_selfhost_parity.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe --all --frontend
```

The last command runs both drivers with `--syntax-only` and compares exit
status and diagnostics. For each positive fixture the selfhost `ast` and
`symbols` modes must produce a program and a symbol table. Syntax errors
must fail both modes without creating an artifact.
A semantic error may pass this phase. Keep the IR
comparison above to check those errors as well.

Both modes validate syntax through the shared passes before generating
source-level summaries. This preserves source expressions before constant
folding. The `tokens` dump preserves the spelling
of each string, including nested interpolations. The extended suite checks
the three dumps separately from native and selfhost LLVM output.

The first command checks the mappings for 186 productions, validates
fixture paths and compares 53 reserved spellings and 65 operators with
the lexer. It also accounts for all 962 `.t` and `.csec` sources under
`tests`. The main comparison covers 896,
eleven are imported by test programs, and 55 have dedicated runners.
A new test source without a validation path fails this check.

The dedicated tests use `run_extended_parity.py` for the 33 branch
coverage programs, five runtime errors, three platform-specific inputs,
seven verifier inputs, macro expansion and batch isolation. The remaining
four sources are exercised by `check-script-engine` and `run_hot_reload.ps1`.
The inventory checks how sources are assigned. Run the matching suites
on each supported platform to test their behavior.

The second command compares IR bytes on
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

Run the suite with the native compiler and its CMake stage 2 driver.
Put the matching LLVM tools on PATH so the suite can validate emitted IR.
The compiler uses the linked LLVM backend for object output.

```sh
python tests/run_full_validation.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe
```

The default run checks the grammar index, IR and diagnostic parity, CLI and
REPL behavior, generated combinations, declarations and program execution.
`run_extended_parity.py` also covers [branch probes](branch-coverage.md),
runtime tensor errors, platform-specific native calls and the verifier.
It compiles the examples, runs the tensor and sample regressions, and
checks that a project module and a standard module with the same file
name keep distinct private symbols. With Z3 it also checks frame auditing,
`--verify-frame`, failure of the external checker and overflow reporting.
When Z3 is unavailable it checks the unsupported-verifier diagnostic on
every driver. The CI option `--quick` selects the index, parity smoke cases
and all 64 generated programs. The generator checks every pair across five
four-valued axes and every triple of seed, storage and transformation.
The full run uses all 1,024 combinations of these five axes. It distributes
a sixth fixed-width arithmetic axis across the set and checks pairwise
coverage. It also tests 256 invalid variants for a diagnostic and no IR.
Valid program output is checked against an independently calculated value.
Use `--case` with the printed case name in `generate_grammar_cases.py` to
reproduce failures. It saves both the original and a simplified input.

`run_differential_tests.py --all` checks JIT execution at O0 and O2 plus
selected O2 executables. Use `--all --all-aot` for all positive executables.
Only the low byte of the exit code is recorded in the expectation files.
The cross-run comparison includes the full code and both output streams.
The loopback test binds a temporary local port. Leak assertions use the
existing exception list for tensor programs that terminate with errors.

### Bootstrap

Use matching LLVM tools, including `llvm-as`, and the build dependencies in
[the selfhost guide](../selfhost/README.md). Replace the executable paths
with `Debug/tess` and `Debug/tess-selfhost-stage2` on Unix Debug builds.

```sh
python tests/build_bootstrap_stages.py x64/Release/tess.exe --output .worklog/stages
python tests/run_full_validation.py x64/Release/tess.exe x64/Release/tess-selfhost-stage2.exe --bootstrap .worklog/stages --strict
```

The native executable builds stage 1 from `selfhost/src/compiler.csec`.
Every subsequent build uses the previous stage. The builder checks that
the compiler IR calls the individual passes, compiles and executes the
subset probe, and compares the IR of the probe and the compiler across
all four stages. A missing memory grant must produce the `--memory-map`
authorization diagnostic even when the stages use a bundled standard
library. A temporary copy of the Tessera driver records when it
builds a procedural macro module. This also checks that `--run` and
`--run-ir` re-enter the same driver in child processes.

Use `--strict` to enable `--differential --diagnostics --compare-ir` for each
stage. Each rejection requires exit code 1, matching diagnostics including
locations and no output file. Each executable fixture requires byte-identical
LLVM IR, successful assembly, the expected exit code and matching output
from the native and stage JITs. The network test uses a local server. A
parse-only fixture checks syntax acceptance and the expected AST shape.
The runner compares stages 2 through 4 with stage 1 and reports missing
inputs and differences in status, exit code, artifact digest and streams.
The default bootstrap mode performs a smaller set of checks and distinguishes
IR-only validation from execution. The strict suite also runs the CLI and REPL
checks on every stage. It repeats the generated combinations, declaration
suite and full O0/O2 JIT and O2 executable comparison with stage 4.
The stage 4 CLI check also builds and runs a standalone program with
`--static`. This check requires a C++ compiler and the runtime sources.
Use `--require-verifier` when the build includes Z3. It makes a missing
verifier or missing proof fixtures a failure.

The default reports directory is `.worklog/validation-reports`. CI retains
JSON and Markdown reports for each stage on Windows, Linux and macOS
when running the strict checks.

To detect regressions, compare reports made with the same options. Missing
inputs and new failures return a nonzero status. The standalone summary
groups failures by observed symptom. A group can have multiple root causes.

```sh
python tests/summarize_bootstrap.py current.json --baseline previous.json --output summary.md
```

### Branch accounting

Use a Clang build with `-fprofile-instr-generate -fcoverage-mapping` on
the front end and the profile runtime linked. For the full runner also instrument
type_checker, codegen, BlockNode, BinaryExpressionNode, FunctionCallNode,
IfStatementNode, MatchExpressionNode and ReturnStatementNode. Place the native runtime next
to the instrumented executable. Use the corresponding llvm-profdata and
llvm-cov versions. Run from the same checkout used to compile the binary.

```sh
python tests/collect_branch_coverage.py path/to/tess .worklog/frontend.profdata
python tests/check_branch_coverage.py path/to/tess .worklog/frontend.profdata --report .worklog/branches.json
```

The full runner with `--coverage path/to/tess` passes `--emit-ir --extended`
to the collector and generates one combined report covering the front
end, the number, UTF-8 and interpolation scanners and the eight analysis and code generation
files. See [branch coverage](branch-coverage.md) for the measurements. Summary counts come from llvm-cov export. The list
of source locations from llvm-cov show may repeat a template condition
for different instantiations. Use
`--max-missed N` to enforce a ceiling for the same compiler version and
source revision. Each row records the condition location, missing direction
and source line. When both directions are missing, the condition was never
evaluated. Folded outcomes are excluded. An unvisited condition requires
review before it can be called unreachable. Syntax probes include invalid
inputs and do not measure semantic analysis, code generation or execution.
