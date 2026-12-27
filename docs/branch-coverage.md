# Compiler branch coverage

The [grammar suite](grammar-coverage.md) checks programs and diagnostics.
Branch coverage measures which decisions in the compiler these inputs exercise.
Use the same instrumented compiler, source checkout, runtime, LLVM tools and
flags for a before and after comparison.

## Reproduce

Build the compiler with Clang source coverage enabled for the files below.
Use `-fprofile-instr-generate -fcoverage-mapping` for compilation and link
the profile runtime. Keep the native runtime beside the executable. Run from
the project root. The report covers 17 translation units and the shared
number scanner header.

```sh
sources="lexer number_literal parser Expression Declaration Statement macro_parser macro_expander macro_proc LatexMathEqParser type_checker codegen BlockNode BinaryExpressionNode FunctionCallNode IfStatementNode MatchExpressionNode ReturnStatementNode"
python tests/collect_branch_coverage.py path/to/tess .worklog/baseline.profdata --emit-ir --extended --baseline
python tests/check_branch_coverage.py path/to/tess .worklog/baseline.profdata --report .worklog/baseline.json --sources $sources
python tests/collect_branch_coverage.py path/to/tess .worklog/compiler.profdata --emit-ir --extended
python tests/check_branch_coverage.py path/to/tess .worklog/compiler.profdata --report .worklog/branches.json --sources $sources
```

The collector includes [17 positive programs](../tests/coverage/positive),
[42 syntax errors](../tests/coverage/syntax.json) and
[14 semantic errors](../tests/coverage/semantic.json). It also verifies
the expansion of the macro fixture against its expected output.
In syntax-only mode, semantic errors must pass parsing. In IR mode, both
negative groups require exit code 1, the specified diagnostic fragment and
no IR output. Positive fixtures must emit nonempty IR that exits with code
zero. The execution profiles are kept separate from compilation counters.
The console alias fixture compiles the input functions without reading stdin.
Memory-region probes contain invalid declarations only.

## Measurement

The Windows clang-cl 22 probe used LLVM 23 libraries. The baseline of
2,193 inputs included the extended generator suite. On the same binary,
73 additional inputs brought the total to 2,266 and raised the rejection
count from 565 to 621. Macro expansion was counted separately. The aggregate
rejection count includes deliberate errors. The dedicated diagnostic tests
check the reasons for rejection.

| Area | Before | After | Remaining |
| --- | ---: | ---: | ---: |
| Lexer, number scanner and parser | 3,565 / 4,624 | 3,764 / 4,624 | 860 |
| Type checker and seven IR generation files | 6,244 / 9,132 | 6,260 / 9,132 | 2,872 |
| Total | 9,809 / 13,756 (71.31%) | 10,024 / 13,756 (72.87%) | 3,732 |

The 215 additional outcomes were in macro expansion (93), expression
parsing (36), the main parser (31), LaTeX formulas (15), type checking
(12), statements (11), the lexer (8), the number scanner (5) and
`IfStatementNode` (4). The number scanner reached 114 of 114 outcomes.
The new cases include invalid nested returns and match guards, duplicate
typed macro parameters, a repeated metavariable used at the wrong depth,
missing limit points, invalid lattice dimensions and overflow just beyond
the maximum unsigned 1,024-bit value. The
[constant branch fixture](../tests/coverage/positive/constexpr_branches.t)
exercises both selected branches and a skipped branch with no `else`.

## Review the remaining outcomes

The companion `branches.summary.json` records LLVM's per-file
`export -summary-only` counts. These drive the optional `--max-missed`
check. The detailed `branches.json` uses `llvm-cov show` to locate gaps.
Location entries can repeat for template instantiations and expansions, so
their sum can differ from LLVM's official total.

| Review label | Entries | Interpretation |
| --- | ---: | --- |
| `condition_not_observed` | 1,206 | The condition was never evaluated. Its reachability is unknown. |
| `outcome_not_observed` | 2,329 | Another outcome ran. Check the missing direction and earlier guards. |
| `shared_location` | 230 | Multiple branch records share a line and column. Inspect the instantiations before attributing a gap. |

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
