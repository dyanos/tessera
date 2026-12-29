# Compiler branch coverage

The [grammar suite](grammar-coverage.md) checks programs and diagnostics.
Branch coverage measures which decisions in the compiler these inputs exercise.
Use the same instrumented compiler, source checkout, runtime, LLVM tools and
flags for a before and after comparison.

## Reproduce

Use Clang with matching `llvm-profdata` and `llvm-cov` tools on the search
path. Follow the [build prerequisites](../README.md) for LLVM and Z3. The
[front-end](../tests/coverage/frontend.txt) and [backend](../tests/coverage/backend.txt)
lists define the files used by CMake and by the report. CMake instruments
20 translation units in `tess_passes`. The report also includes the number,
UTF-8, interpolation and ownership headers compiled into those units.

Run these commands from the project root. The instrumented executables
and runtime go under the selected build tree, separate from regular builds.
The build places a copy of the standard library at `coverage/lib`. Leave
`TESS_LIB_PATH` and `CSEC_LIB_PATH` unset during collection so `std.memory`
resolves to this copy. A different copy is rejected before checking the
memory grant, even when both files contain the same declarations.

```sh
cmake -S . -B build-cov -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCSEC_BRANCH_COVERAGE=ON -DCSEC_WITH_Z3=ON
cmake --build build-cov --target tess tess-frontend-tests
python tests/collect_branch_coverage.py build-cov/coverage/Release/tess .worklog/compiler.profdata --emit-ir --extended --frontend-tests build-cov/coverage/Release/tess-frontend-tests
python tests/check_branch_coverage.py build-cov/coverage/Release/tess .worklog/compiler.profdata --report .worklog/frontend.json --max-missed 0
python tests/check_branch_coverage.py build-cov/coverage/Release/tess .worklog/compiler.profdata --report .worklog/branches.json --include-backend --max-missed 0
```

On Windows, use the x64 Visual Studio developer prompt. Configure with
`-DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl`, use the
`.exe` suffix for both executables, and set `-DCSEC_RELEASE_DLL_CRT=ON`
when LLVM uses the DLL CRT. Set `LLVM_DIR` to the LLVM CMake package
directory if it is outside the default search path.

To compare against the original corpus, collect a separate profile with
`--baseline` in place of `--frontend-tests` and its argument. Check that
profile without a missed-branch limit. This omits the direct API tests,
targeted probes and macro expansions.

The collector includes [33 positive programs](../tests/coverage/positive),
[302 syntax errors](../tests/coverage/syntax.json),
[9 malformed UTF-8 inputs and 10 truncated strings and a final line comment](../tests/collect_branch_coverage.py),
[14 semantic errors](../tests/coverage/semantic.json) and
[221 additional diagnostics](../tests/coverage/diagnostics.json). It also verifies
both macro expansion fixtures against their expected output.
In IR mode, the grammar suite and the coverage collector share the same
checks for the exit status, IR file and required diagnostics. This includes
the reason for rejecting the memory region without a grant. Inputs marked
`.parse.t` have no IR expectation.

In syntax-only mode, semantic errors must pass parsing. In IR mode, all
negative cases require exit code 1, the specified diagnostic fragment and
no IR output. Positive fixtures must emit nonempty IR that exits with code
zero. The execution profiles are kept separate from compilation counters.
The console alias fixture compiles the input functions without reading stdin.
CLI memory-region probes contain invalid declarations only. The unit tests
parse valid regions without accessing memory.

Build both targets from the same instrumented `tess_passes` objects. The
collector runs the unit executable in the repository root so it can load the
LLVM IR fixtures. It requires a successful exit and a fresh raw profile.
The full validation runner also accepts `--coverage path/to/tess` together
with `--frontend-tests path/to/tess-frontend-tests` to enforce zero missed
front-end outcomes independently of the combined report. Pass
`--max-missed 0` to the full validation runner to enforce the same limit
across all 24 files. This uses the integer count of missed outcomes, so
a percentage rounded to 100% cannot satisfy the check on its own.

## Lexer regression check

After collecting the extended profile above, run the following command
to fail on any missed outcome in the four lexer sources.

```sh
python tests/check_branch_coverage.py path/to/tess .worklog/compiler.profdata --sources lexer identifier_utf8 number_literal interpolation --report .worklog/lexer.json --max-missed 0
```

The Windows clang-cl 22 build with LLVM 23 libraries recorded 2,784
inputs, including 1,121 rejections, and two macro expansions. The collector writes the truncated inputs as bytes so that
no final newline masks the last character. The final dollar sign tests
lookahead during an unsuccessful interpolation scan. A dangling backslash
in a plain, `u` or `U` string must report the opening token and its position.

| Source | Observed | Total |
| --- | ---: | ---: |
| `lexer` | 188 | 188 |
| `interpolation` | 98 | 98 |
| `identifier_utf8` | 44 | 44 |
| `number_literal` | 114 | 114 |

## Front-end outcomes

The extended CLI corpus and the [direct API tests](../tests/coverage/frontend_unit.cpp)
together exercised 4,492 of 4,492 branch outcomes across the twelve tracked
front-end sources. The four scanner sources above contribute 444 outcomes.

| Source | Observed | Total |
| --- | ---: | ---: |
| `macro_expander` | 782 | 782 |
| `parser` | 622 | 622 |
| `macro_proc` | 254 | 254 |
| `Expression` | 902 | 902 |
| `macro_parser` | 214 | 214 |
| `LatexMathEqParser` | 549 | 549 |
| `Statement` | 535 | 535 |
| `Declaration` | 190 | 190 |

At `fc18054` the same source list recorded 4,255 of 4,666 outcomes.
Removing duplicate parsing paths and using concrete declaration return types
changed the number of branch outcomes. No files or branch locations were
excluded from the previous measurement scope. The tests also exercise
partial token streams, macro fragments, parser recovery, synthetic ASTs and
failed macro loads. These paths may be unreachable through the CLI alone.

## Combined outcomes

At `230c03a`, adding the type checker and seven code generation files gave 10,791 of
13,624 outcomes (79.21%) in the combined report.

The earlier Windows measurement recorded 13,120 of 13,120 outcomes in 20
files. The refactored compiler separates the built-in table, overload
resolution, platform calls and ownership flow. All four new files and the
original 20 remain in scope. The denominator changed as duplicate logic
and redundant conditions were removed.

With clang-cl 22 and LLVM 23 libraries on Windows, the combined profile
covered **12,972 of 12,972** outcomes at `7e6e5e2`. The front-end and
combined reports both passed with `--max-missed 0`. The two additional
outcomes since `c07d2bd` distinguish a diagnostic during code generation
from a type query in an earlier pass. The [session tests](../tests/coverage/codegen_unit.cpp)
also check that an inner failure leaves the outer request usable.

| Source | Observed | Total |
| --- | ---: | ---: |
| Front end (12 files above) | 4,492 | 4,492 |
| `type_checker` | 4,478 | 4,478 |
| `ownership_flow` | 34 | 34 |
| `codegen` | 982 | 982 |
| `BlockNode` | 290 | 290 |
| `BinaryExpressionNode` | 1,144 | 1,144 |
| `FunctionCallNode` | 836 | 836 |
| `call_builtins` | 14 | 14 |
| `call_resolution` | 208 | 208 |
| `call_platform` | 244 | 244 |
| `IfStatementNode` | 48 | 48 |
| `MatchExpressionNode` | 180 | 180 |
| `ReturnStatementNode` | 22 | 22 |

The existing `tess-frontend-tests` target also runs the type checker and
LLVM generation tests. These exercise incomplete ASTs and symbol tables,
ownership across control flow, generic inference, nested match diagnostics,
closure calls, cleanup and generated LLVM instructions. Several tests
construct states that earlier passes reject. Branch coverage therefore
includes both CLI and direct API observations. It does not establish that
every program or every native and selfhost execution path is equivalent.

The measurement applies to the listed C++ sources and headers. It
does not measure the Tessera driver, prove semantic correctness, or cover
all possible branch combinations. Use the [grammar suite](grammar-coverage.md)
to compare compiler behavior.

## Historical comparison at `5155f17`

The Windows clang-cl 22 probe used LLVM 23 libraries. Both columns use
the same updated binary. The first used the collector and fixtures from
`0da4bcf` (2,266 inputs, 621 rejected). The second used the expanded suite
(2,473 inputs, 815 rejected). Each also checked one macro expansion.
The `--baseline` option above omits all targeted fixtures, including those
in the first column. The previous build's 4,624 front-end outcomes changed
when the lexer and parser changed.

| Area | Previous suite | Expanded suite | Remaining |
| --- | ---: | ---: | ---: |
| Front end | 3,778 / 4,660 (81.07%) | 4,086 / 4,660 (87.68%) | 574 |
| Type checker and seven IR generation files | 6,260 / 9,132 (68.55%) | 6,264 / 9,132 (68.59%) | 2,868 |
| Total | 10,038 / 13,792 (72.78%) | 10,350 / 13,792 (75.04%) | 3,442 |

| Front-end source | Previously missed | Still missed | Newly observed |
| --- | ---: | ---: | ---: |
| `macro_expander` | 183 | 126 | 57 |
| `Expression` | 128 | 119 | 9 |
| `parser` | 103 | 82 | 21 |
| `macro_proc` | 78 | 68 | 10 |
| `LatexMathEqParser` | 164 | 65 | 99 |
| `Statement` | 100 | 45 | 55 |
| `macro_parser` | 44 | 43 | 1 |
| `Declaration` | 28 | 24 | 4 |
| `lexer` | 38 | 2 | 36 |
| `identifier_utf8` | 16 | 0 | 16 |
| `number_literal` | 0 | 0 | 0 |

The [identifier tests](../tests/coverage/positive/identifier_limits.t) cover
valid scalar boundaries and characters next to the mathematical operator
ranges. Byte fixtures exercise invalid encodings without a text decoder.
The [formula tests](../tests/coverage/positive/latex_front_numbers.t) check
numeric values and both directions of comparisons. The results of `\pm`
and `\mp` still need a separate language design decision. Their existing
behavior is unchanged.

## Review of the remaining outcomes at `5155f17`

The companion `branches.summary.json` records LLVM's per-file
`export -summary-only` counts. These drive the optional `--max-missed`
check. The detailed `branches.json` uses `llvm-cov show` to locate gaps.
Location entries can repeat for template instantiations and expansions, so
their sum can differ from LLVM's official total.

| Review label | Entries | Interpretation |
| --- | ---: | --- |
| `condition_not_observed` | 1,138 | The condition was never evaluated. Its reachability is unknown. |
| `outcome_not_observed` | 2,125 | Another outcome ran. Check the missing direction and earlier guards. |
| `shared_location` | 212 | Multiple branch records share a line and column. Inspect the instantiations before attributing a gap. |

For example, `parseAnnotationStatement` in [Declaration.cpp](../src/Declaration.cpp)
checks for an identifier or keyword before calling `parseAnnotationExpression`.
This prevents the literal alternatives in [parser.cpp](../src/parser.cpp) from
running through that caller. Keep these branches in the count until the
grammar and the implementation are reconciled.

The [type checker](../src/type_checker.cpp) rejects a resolved integer
`match` guard before LLVM generation. The `match_guard` negative case
therefore covers the diagnostic without reaching the integer conversion
in [match code generation](../src/MatchExpressionNode.cpp). Likewise,
`match_unit` requires a type error when all branches produce `Unit` in an
`Int` function. The [mixed return case](../tests/positive/03_control_flow/049_match_return.csec)
checks that only branches reaching the merge contribute a value.
The fallback for unresolved patterns requires separate review. The type
checker sets `patternsResolved` for ordinary checked matches, so those
programs take the resolved path. The `DiagnosticScope` constructor in the type
checker has multiple template instantiations at one location. None of these
review categories is excluded from the LLVM threshold. A missing observation
alone cannot prove that a path is unreachable.
