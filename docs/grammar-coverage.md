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
