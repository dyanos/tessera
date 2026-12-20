# Macros — Implementation and Test Plan

Design: [macros-design.md](macros-design.md). This file fixes the order of work and how each step is
checked. A step is done only when its tests pass and the regression gate (§3) is unchanged.

## 1. Test infrastructure (T0, first)

- `tests/macros/positive/*.t`: each program checks its own results and returns a distinct non-zero
  code per failed check (`return 0` = pass), like `tests/positive/14_language`.
- `tests/macros/negative/*.t`: first line `// expect-error: <substring>`. Compilation must fail and
  stderr must contain the substring. Optional `// expect-line: N` checks the reported line.
- `tests/macros/expand/*.t` + `*.expected`: `tess --expand` output must equal the file.
- `tests/run_macros.ps1`: runs the three groups (`--emit-ir` then `--run-ir`, 20 s timeout each),
  checks that no emitted `.ll` contains the hygiene marker byte `\x01`, prints a pass/fail table and
  exits non-zero on any failure. `-Filter` selects files.
- Local regression gate script `tests/run_macro_regression.ps1`: for every `tests/positive/**` fixture,
  the exit-code pair (`--emit-ir`, `--run-ir`) of the new build must equal the pair of the baseline
  build (`x64/Debug/tess.baseline.exe`, copied from a build of the branch point before any change).
  Plus `run_negative.ps1` and `semantic_negative` must still all fail.

## 2. Steps

Each row: what is built, then the fixtures that prove it. Steps run in this order; the full
regression gate runs after each phase (D, H, P), the macro runner after every step.

### Phase 0 — preparation
| Step | Work | Tests |
|---|---|---|
| T0 | runners above; baseline exe + baseline results | runners pass on an empty fixture set; baseline results recorded |
| C0 | `Token::expansion`, `Parser::quietErrors`, `parseFragment`, CMake/vcxproj entries | build OK; regression gate identical |

### Phase D — declarative macros
| Step | Work | Tests |
|---|---|---|
| D1 | collector + definition validation | neg: missing `=>`, unknown fragment kind, duplicate metavariable, unknown metavariable in body, `$e:expr` followed by `+`, duplicate macro, macro with no rules, unclosed `{`. pos: `macro` still usable as an identifier; macro used before its definition |
| D2 | matcher | pos: one fixture per fragment kind (`ident expr ty pat stmt block item literal tt`); `*`/`+`/`?` with and without separator; nested repetition; rule order (first match wins). neg: no rule matches (message lists each rule and the failing token); `+` with zero items |
| D3 | transcription + splicing | pos: `square!(a + b)` precedence; statement macro producing several statements; top-level macro producing functions; method call after a macro (`m!(x).len()`); recursive `maxOf!`; macro call inside macro arguments; `()`, `[]`, `{}` delimiters; templates using `>>` generics. neg: depth limit; empty expansion in expression position; repetition count mismatch |
| D4 | built-ins | pos: `stringify!`, `concat!`, `line!`, `column!`, `file!`, `ident_concat!`. neg: `compile_error!` reports the outermost call line |
| D5 | diagnostics + `--expand` | neg: type error inside expanded code prints `in expansion of` chain; expand: `--expand` output for a small program |

### Phase H — hygiene
| Step | Work | Tests |
|---|---|---|
| H1 | marks in identifier tokens; parser compares base names (types, contextual words, attributes) | pos: template using `Int`, `Array<Int>`, `Tensor`, contextual words, `[@Intrinsic]`-free attribute |
| H2 | resolution pass for each binding form + type namespace + item renaming | pos, one per binder, each with caller and macro using the same name: `val`/`var`, parameter of a macro-defined function, `for`, lambda parameter, short lambda, `match` binding, `is` pattern, `let-else`, destructuring, `map`/`filter`/`reduce` variables, template parameter, macro-defined `class`/`struct`/`enum`. pos: item named through `$name:ident` is callable; neg: item named literally in the template is not callable from the caller |
| H3 | top-level references shadowed by caller locals/parameters | pos: macro using global `scale` called where a local and where a parameter `scale` exist; named arguments to that function still work |
| H4 | final check | runner's `\x01` scan; a unit fixture that would leak (DSL block binder) compiles and behaves unhygienically as documented |

### Phase P — procedural macros
| Step | Work | Tests |
|---|---|---|
| P1 | `lib/std/macro.t` (`Tok`, `TokenStream`, `Ident`, `quote!`), runtime lexer binding | pos: an ordinary program using `TokenStream` (no macro host) |
| P2 | `import macro`, child-process build of the macro module to `.obj` with entry wrappers, cache, in-process JIT load, function-like call | pos: `sum!(1, 2, 3)` from a proc macro; second compile reuses the cache (object timestamp unchanged). neg: macro panics/returns error → compile error at call site; module that fails to build |
| P3 | `ctx` hygiene | pos: proc macro mixing pass-through and generated identifiers with a caller local of the same name; `Ident.callSite` binds caller name |
| P4 | attribute + derive | pos: `[@Derive(Show)] struct`, attribute macro wrapping a function. neg: unknown derive name |

### Phase G — sync and docs
| Step | Work | Tests |
|---|---|---|
| G1 | `docs/grammar.md`, `docs/syntax.md`, `LANGUAGE_SPEC.md`, `syntax.pegjs`, tmLanguage, editor `lexer.rs`/`docs.rs`, vim syntax | editor `cargo test`; doc examples compiled as fixtures |
| G2 | self-host reports `macros are not supported` | self-host on a macro fixture prints the message |

## 3. Regression gate

After each phase: `run_macros.ps1` all green; `run_macro_regression.ps1` shows no exit-code change in
`tests/positive/**`; `run_negative.ps1` all fail as before. The full `tests/run_suite.sh` (~2 h) runs
once at the end in the background.

## 4. Result (2026-12-08)

| Step | Status |
|---|---|
| D1–D4, H1–H3, P2–P4, G1 | done; fixtures in `tests/macros/` pass |
| D5 | parse errors carry the `in expansion of` chain; type errors report the call line without it |
| H2 | `map`/`filter`/`reduce` variables are handled by the pass but have no fixture yet |
| P1 | `std.macro` calls into the compiler (`tess_ts_*`), so it is tested only inside a macro module (`p2_proc.t`), not as an ordinary program |
| P2 | the child build emits `.ll` instead of `.obj` |
| P3 | token origin flags instead of `ctx`; `callSiteIdent` instead of `Ident.callSite` |
| G2 | not done (self-host) |
| Regression gate | `run_macro_regression.ps1` shows no change against the HEAD baseline; full `run_suite.sh` not run |
