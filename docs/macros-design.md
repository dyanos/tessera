# Macros — Design

Status: implemented in the direct compiler; the self-host compiler is not done (section 9). Section 12 lists where the implementation differs from the first draft.

Tessera gets two kinds of macros:

- **Declarative macros** (`macro name { (pattern) => { template }; ... }`), matched on token trees,
  like Rust's `macro_rules!`.
- **Procedural macros**: ordinary Tessera functions from a separate module that take a `TokenStream`
  and return one. Three forms: function-like (`name!(...)`), attribute (`[@name(...)] item`) and
  derive (`[@Derive(Name)] class/struct`).

Both are **fully hygienic**: an identifier a macro introduces can only bind or refer to identifiers
introduced by the same expansion, or to top-level names. It never captures or is captured by a
local of the caller. Identifiers that come from the call's arguments keep the caller's meaning.

The C++ compiler is implemented first. The self-host compiler follows (section 9).

---

## 1. Where it fits

The native driver in `src/compiler_driver.cpp` and the self-hosted driver in
`selfhost/src/bootstrap.csec` use the same passes. Each invocation owns its
macro registry, expansion state and procedural macro JIT.

```
expandImports (records `import macro` modules)
  → prepareProcMacros     register typed macros and load procedural macros
  → Lexer
  → MacroCollector        collect `macro` definitions, drop their tokens            (§3)
  → Parser                expands `name!(…)` / macro attributes in place, on tokens (§4, §6)
  → resolveHygiene        rename marked binders, resolve marked references          (§5)
  → lowerSugar → … (unchanged)
```

Expansion happens during parsing because the parser is the only component that knows whether
a call sits in expression, statement or item position, and the fragment matchers (`$e:expr`, …)
reuse the parser's own entry points. Expanded tokens are spliced into the parser's token vector at
the call site, so everything after expansion, including nested macro calls in the result, goes
through the normal parser.

---

## 2. Syntax

### 2.1 Definition

```ts
macro square {
    ($x:expr) => { $x * $x };
}

macro swap {
    ($a:ident, $b:ident) => {
        val tmp = $a;
        $a = $b;
        $b = tmp;
    };
}

macro maxOf {
    ($x:expr) => { $x };
    ($x:expr, $($rest:expr),+) => {
        if ($x > maxOf!($($rest),+)) { $x } else { maxOf!($($rest),+) }
    };
}
```

- `macro` is a contextual word: it starts a definition only at top level followed by an identifier
  and `{`. It stays a valid identifier elsewhere.
- Rules are tried in order. The first rule whose pattern matches all input tokens wins.
- Matcher delimiters `( )`, `[ ]`, `{ }` are interchangeable at the rule level, as in Rust.
- `$$` in a template emits a literal `$` token (LaTeX `$…$` stays usable inside templates).

### 2.2 Invocation

```ts
val a = square!(n + 1);       // expression position
swap!(x, y);                  // statement position
maxOf![1, 2, 3];              // any delimiter
```

`ident ! (` / `[` / `{` is unambiguous: `!` is only a prefix operator today and `!=` is its own token.

### 2.3 Fragment specifiers

| Spec | Matches | Parsed by |
|---|---|---|
| `ident` | one identifier (not a keyword) | token check |
| `expr` | an expression | `Parser::parseExpression` |
| `ty` | a type | `Parser::parseType` |
| `pat` | a match pattern | `Parser::parsePattern` |
| `stmt` | one statement without the trailing `;` | `Parser::parseStatementWithoutLine` |
| `block` | `{ … }` | `Parser::parseBlock` |
| `item` | a top-level declaration | `Parser::parseTopStatement` |
| `literal` | one literal token, optionally preceded by `-` | token check |
| `tt` | one token tree | token-tree reader |

Follow-set rule (checked at definition time, as in Rust): `expr` and `stmt` may only be followed by
`=>`, `,` or `;`; `ty` and `pat` by `=>`, `,`, `=`, `|`, `;`, `:`, `>`, `{`, `[`, `if` or `in`. This
keeps matching deterministic without backtracking.

### 2.4 Repetition

`$( … ) sep? op` with `op` ∈ `*`, `+`, `?`. `sep` is a single token other than a delimiter or `op`.
In a template, a repetition must use at least one metavariable bound at the same depth, and every
metavariable used in it must have the same repeat count (otherwise: definition-time or
expansion-time error, as in Rust).

### 2.5 Built-in macros

| Macro | Result |
|---|---|
| `stringify!(tts)` | string literal of the tokens |
| `concat!(lit, …)` | one string literal |
| `line!()`, `column!()`, `file!()` | position of the outermost call site |
| `compile_error!("msg")` | compile error at the call site |
| `ident_concat!(a, b, …)` | one identifier, carrying the hygiene marks of the first part |

---

## 3. Collection

`MacroCollector` runs on the token vector before parsing:

1. Scan top-level tokens for `macro IDENT {`. Read the body as a token tree.
2. Parse the rules into `MacroDef { name, vector<Rule{ Matcher, Template }> }`. Matchers and
   templates are trees of `Token | MetaVar{name, kind} | Repeat{children, sep, op} | Group{delim,
   children}`.
3. Validate: duplicate metavariables, unknown fragment kinds, follow-set violations, unbalanced
   delimiters. Errors use the definition's line/column.
4. Remove the definition tokens from the vector.

Since collection is a pre-pass, a macro can be used before its definition in the file, and an
imported module's macros are visible to the importer (imports are textual). Two definitions with
the same name are an error.

---

## 4. Expansion

### 4.1 Matching

The input is the token-tree list between the call delimiters. Matching walks the matcher tree
left to right:

- literal token: exact match on type and text;
- `MetaVar`: for `ident`/`literal`/`tt`, take tokens directly; for parsed kinds, run a fresh
  `Parser` on the remaining input slice and take as many tokens as it consumed (the parser API gains
  `size_t Parser::parseFragment(FragmentKind, const vector<Token>&, size_t from)`, returning the
  number of tokens consumed or throwing);
- `Repeat`: loop while the next token can start the repeated sub-matcher (first-set check), consume
  `sep` between iterations.

The follow-set rule makes every decision local: no rule needs backtracking inside one rule. A failed
rule is discarded as a whole and the next one tried.

Bindings: `map<string, Binding>` where `Binding` is either a token range or a list of nested
`Binding`s per repetition level.

### 4.2 Transcription

The template is walked with the bindings. Each metavariable is replaced by its tokens. An `expr` or
`ty` fragment is wrapped in `( … )` so precedence holds (`square!(a + b)` → `(a + b) * (a + b)`).
A parenthesised single expression or type is already a plain grouping in the grammar.

### 4.3 Splicing

| Call position | Spliced as |
|---|---|
| expression (`parsePrimaryExpression`) | `( result )`; the result must parse as one expression |
| statement | the result tokens; any number of statements |
| top level | the result tokens; any number of items |

The parser replaces the call's tokens `[start, end)` in its token vector with the result and
re-parses from `start`. Saved backtracking positions are all `≤ start`, so they stay valid.

Every spliced token gets `Token::expansion` (index into an expansion table holding macro name and
call-site position). Diagnostics on such tokens print the call site and an
`in expansion of name!` chain.

Recursion limit: 128 nested expansions (`--macro-depth=N` to change).

---

## 5. Hygiene

### 5.1 Model

Marks-and-renaming (Dybvig/Kohlbecker), restricted so it fits a compiler whose later passes resolve
names by string.

- Every expansion gets a fresh **mark** `m`.
- Template tokens copied into the output get `m` appended to their mark list. Tokens that came
  from the input (metavariable substitutions) keep their marks unchanged.
- Only identifier tokens carry marks. Keywords and operators do not.

An identifier with marks is stored in the token text as `name` + `\x01` + mark list
(`tmp\x011.4`). `\x01` cannot occur in source, so every AST string field that comes from that token
carries the marks without any AST class changing. The parser's word comparisons (`checkWord`,
contextual keywords, built-in type names) compare the base name.

### 5.2 Resolution pass

`resolveHygiene(ProgramNode*)` runs right after parsing, before `lowerSugar`. It walks the AST
with a lexical scope stack (`ast_walk::forEachChild` plus a per-binding-form table):

1. **Binder with marks** (`val`/`var`, parameter, `for` variable, lambda parameter, pattern
   variable, `let-else`, destructuring, top-level `def`/`class`/`struct`/`enum`/`object`): renamed
   to `name'h<k>` with a fresh `k`. `'` is never part of a source identifier, and `#` could not be
   used because the compiler already joins class and method names with it. The binder is recorded
   in the current scope under its full marked name.
2. **Reference with marks**: looked up in the scope stack by the full marked name (same base name
   *and* same mark list). Found → renamed to that binder's new name. Not found → it refers to a
   top-level name: the marks are stripped.
3. **Reference without marks**: looked up by plain name, as the later passes would do. Marked
   binders are invisible to it, because they are stored under their marked name.
4. **Member names** (`a.f`, `a.m()`, named arguments `f(x = …)`, struct field names in a
   constructor, enum variant names after `.`): marks are stripped. Members are looked up on the
   receiver's type, not lexically, so hygiene does not apply.

### 5.3 Names that would be captured

Every reference, marked or not, checks the binders between it and the binder it resolved to (or all
enclosing binders, for a top-level name). A binder there whose final name equals the reference's
final name would capture it once later passes resolve by string; that binder is renamed to
`name's<k>` with all its references. For a parameter, `ParameterNode::externalName` keeps the
written name, so named arguments still match it (`default_arguments.cpp` uses `label()`).

Parameters of a function a macro declares keep their written names unless they are renamed this
way, so callers can use named arguments with them.

Consequence of full hygiene for items: a `def helper()` written literally in a template is
renamed per expansion and the caller cannot call `helper()`. This differs from Rust's
`macro_rules!`, where items are unhygienic. To export an item, take its name as an argument
(`$name:ident`) or build it with `ident_concat!`. Renamed local and item names also appear in
debug info as `name'h<k>`.

### 5.4 Leftover marks

A binding form the pass does not handle (the physics DSL blocks, for example) keeps marked names;
a final sweep strips every remaining mark, so such code behaves unhygienically instead of failing.
`tests/run_macros.ps1` checks that no emitted IR contains the marker byte.

### 5.5 Example

```ts
macro swap { ($a:ident, $b:ident) => { val tmp = $a; $a = $b; $b = tmp; }; }

def main(): Int {
    var tmp = 1;
    var other = 2;
    swap!(tmp, other);
    return tmp;            // 2
}
```

Expansion (mark 1): `val tmp\x011 = tmp; tmp = other; other = tmp\x011;`. The pass renames the
marked binder to `tmp'h1`; the caller's `tmp` is unmarked and keeps its binding.

### 5.6 Deliberate escape

`ident_concat!` and the proc-macro builder `callSiteIdent("name")` create identifiers with the caller's
marks, for macros that must define something the caller names indirectly.

---

## 6. Procedural macros

### 6.1 Writing one

```ts
// lib/mymacros.t
import std.macro;

[@Macro]
def sql(input: TokenStream): TokenStream { … }

[@AttributeMacro]
def route(args: TokenStream, item: TokenStream): TokenStream { … }

[@DeriveMacro("Show")]
def deriveShow(item: TokenStream): TokenStream { … }    // output is added after the item
```

Use:

```ts
import macro mymacros;

[@Derive(Show)]
struct Point(x: Int, y: Int) {}

[@route("GET", "/users")]
def users(): String { … }

val q = sql!(SELECT name FROM users);
```

### 6.2 `std.macro`

`lib/std/macro.csec`. A `TokenStream` is a handle (`struct TokenStream(h: Long)`) to a token list
that lives in the compiler process; the module reaches it through `tess_ts_*` functions that the
compiler binds into the JIT (`src/macro_proc.cpp`), so no serialization is needed.

- Reading: `len`, `isEmpty`, `kind(i)` (the `TokenType` number), `text(i)`, `line(i)`,
  `isIdent(i)`, `isOp(i, op)`, `isInt(i)`, `isString(i)`, `slice(a, b)`, `parts(sep)`,
  `part(sep, i)` (split at top-level separators), `toString()`.
- Struct derives can call `item.fieldCount()`, `item.fieldName(i)` and `item.fieldType(i)`
  on the original item stream. Indices start at zero and constructor fields come first.
  See [Static struct fields](reflection.md) for restrictions and an example.
- Building (each returns the stream): `ident(name)`, `callSiteIdent(name)`, `keyword(text)`,
  `op(text)`, `int(value)`, `str(value)`, `token(from, i)`, `append(other)`, `code(source)`.
- `tokens()`, `parseTokens(source)` (lexes with the compiler's lexer).
- `error(message, at)`: the expansion fails with that message at token `at` of the stream.
- `quote!(... #x ...)` is a built-in: it becomes
  `parseTokens("...").append(x).code("...")`, so the written tokens are re-lexed in the macro.

### 6.3 Running one

Each compiler request owns its code generator, macro registry, token streams and JIT engines.
A child compiler process builds the macro module. The requesting compiler loads and runs it in
the request's LLVM contexts. On completion or error, engines are destroyed before those contexts.

1. `expandImports` handles `import macro m;` / `import macro "path.t";` by recording the module path
   instead of inlining it.
2. Typed macros are registered in memory without creating a cache directory.
   On a procedural macro cache miss the compiler runs itself with
   `tess --proc-macro-module --emit-ir -o <cache>/<temporary> m.t`. With
   `--proc-macro-module` the compiler parses the module once, finds the `[@Macro]`,
   `[@AttributeMacro]` and `[@DeriveMacro("Name")]` functions, and appends
   `def __tess_macro_<f>(args: Long, item: Long): Long` wrappers plus
   `def __tess_macro_list(): String` (`f:name`, `a:name`, `d:Derive=function` lines). `<hash>`
   covers the expanded source, transitive imports, library search paths, driver options and compiler
   file identities. The child inherits explicit library roots. It writes a unique temporary file in
   `$CSEC_CACHE` or `.tess-cache/` next to the main file. A successful build publishes the complete
   IR by renaming that file to `<stem>-<hash>.ll`. A failed build prints the child log and removes its temporary files.
3. The IR is loaded into an MCJIT engine (as `--run-ir` does) with runtime symbols resolved from the
   loaded `System.Native` library and `tess_ts_*` from the compiler. `__tess_macro_list` registers the
   macros.
4. Each invocation wraps the input tokens in streams, calls the wrapper and reads the result stream.
   A crash inside a proc macro crashes the compiler, as in Rust.

### 6.4 Hygiene for proc macros

Each token in a stream records where it came from. Tokens copied from the input keep their text,
marks included, so they keep the caller's meaning. Identifiers the macro creates (`ident`, `code`,
`parseTokens`, `quote!`) get the fresh mark of the expansion, so §5 applies unchanged.
`callSiteIdent` copies the marks of the call's name token: the identifier means what it would mean
had the caller written it.

A proc macro's own top-level names do not exist in the user's program, so generated code may only
refer to names visible at the call site, like Rust's `proc_macro` crates.

### 6.5 Attributes and derive

- `[@name(args)] item` where `name` is a registered attribute macro: the parser records the item's
  token range, calls the macro with `(args, item)` and splices the result in place of the
  attribute and the item.
- `[@Derive(A, B)] item`: the item is parsed normally; each named derive macro receives the item
  tokens and its output is spliced after the item.
- Unknown attribute names keep today's behaviour (ordinary attributes such as `[@DllImport]`).

---

## 7. Diagnostics

- Definition errors: at the offending token inside the `macro` body.
- No rule matched: at the call site, listing each rule and the token where it failed.
- Parse errors inside expanded code: at the call site, followed by
  `note: in expansion of name! at line L, column C` for each level. Spliced tokens carry the call
  site's line, so type and code-generation errors point at the call line, without the chain.
- `--expand` prints the token stream after expansion; identifiers written in a macro body show their
  marks as `name'k`.

---

## 8. Files

| Area | Files |
|---|---|
| Token expansion id | `src/token.h` |
| Collector, matcher, transcriber, built-ins, `--expand` printer | `src/macro_expander.{h,cpp}` |
| Splicing, fragment parser, attribute/derive | `src/macro_parser.cpp`; hooks in `parser.cpp`, `Expression.cpp`, `Statement.cpp`, `Token.cpp` |
| Hygiene pass | `src/macro_hygiene.{h,cpp}`; `Type` friend in `type.h`; `ParameterNode::externalName`; `default_arguments.cpp` |
| Proc macros | `src/macro_proc.{h,cpp}`, `src/compiler_services.cpp` (imports, child build and cache), `src/compiler_options.cpp` (driver options) |
| Library | `lib/std/macro.csec` |
| Tests | `tests/macros/**`, `tests/run_macros.ps1` |
| Grammar sync | `docs/grammar.md`, `docs/syntax.md`, `LANGUAGE_SPEC.md` §20, `syntax.pegjs`, tmLanguage, vim, editor `docs.rs` |

---

## 9. Self-host (later)

The self-host lexer/parser (`csec_compiler.csec` + `native_runtime/*.inc`) is procedural and keeps
tokens in flat arrays, so the same token-level design ports directly: collector and matcher over the
token arrays, splice into the array, marks encoded in the token text. The hygiene pass needs the
self-host's binder list. Proc macros need a JIT host in the self-host; until it exists they stay C++-only. Until then the self-host reports `macros are not supported` on `macro` / `name!(`.

---

## 10. Implementation units

Each unit ends with fixtures that test it in isolation.

| # | Unit | Done when |
|---|---|---|
| D1 | Collector + definition validation | negative fixtures for each definition error; definitions are removed |
| D2 | Matcher (literals, `ident`/`literal`/`tt`, parsed fragments, repetitions) | positive fixtures per fragment kind and repetition op |
| D3 | Transcriber + splicing in expr/stmt/item positions, recursion limit | `square!`, `swap!`, recursive `maxOf!`, item-generating macro |
| D4 | Built-in macros | one fixture per built-in |
| D5 | Diagnostics + `--expand` | negative fixtures check messages and positions (parse errors only, §7) |
| H1 | Mark encoding + parser base-name comparisons | a macro using contextual words still parses |
| H2 | Resolution pass for every binding form + final check | one fixture per binding form (caller and macro both bind the same name) |
| H3 | Shadowed top-level references (§5.3) | caller local / parameter named like a global used by the macro |
| P1 | `std.macro` library | library fixture without any proc macro |
| P2 | `--proc-macro-module`, cache, JIT load, call | function-like proc macro fixture |
| P3 | Proc-macro hygiene (origin of each token, §6.4) | fixture mixing pass-through and generated identifiers |
| P4 | Attribute and derive macros | `[@Derive(Show)]`, attribute macro fixture |
| G1 | Grammar/editor/spec sync | files in §8 updated |
| S1 | Self-host (separate task) | — |

Order: D1 → D2 → D3 → H1 → H2 → H3 → D4 → D5 → P1 → P2 → P3 → P4 → G1.

---

## 11. Risks

- **Missed binding forms.** An unhandled form falls back to unhygienic names (§5.4); fixtures cover the common forms.
- **`'` in symbol names** for hygienic top-level functions: checked with the Windows linker
  (`h2_private_item.t` as an executable); ELF and Mach-O not yet checked.
- **Splicing and parser state.** Parser state other than `position` (`templateTypeParams`,
  `specificationParseDepth`) is untouched by splicing, but fragment sub-parsers start fresh, so a
  `$t:ty` naming a template parameter of the enclosing declaration must see the caller's
  `templateTypeParams`. The fragment parser copies them.
- **Proc-macro crash.** Runs in the compiler process; a crash in a macro ends the compilation.
- **Proc-macro trust.** Proc macros run arbitrary code at compile time, like Rust's. `import macro`
  makes that explicit in the source.

---

## 12. Differences from the first draft

- Hygienic names use `'` (`x'h3`, `x's4`) instead of `#`, which the compiler already uses to join
  class and method names.
- Shadowed parameters are renamed with an external name for named arguments, instead of being
  rebound with `val x#s = x` (the rebinding left the parameter name in scope).
- Proc macros exchange token-stream handles with the compiler instead of a text wire format, and the
  child build emits IR (`.ll`), not an object file.
- `TokenStream.parse` uses the compiler's lexer through the JIT instead of the runtime's `csec_lex_*`
  helpers; `std.macro` therefore works only inside a macro module.
- Type and code-generation errors inside an expansion report the call line without the expansion
  chain (§7).
- Unknown binding forms degrade to unhygienic instead of an internal error (§5.4).
- A file ending in a comment after a block used to fail to parse; the top-level loop now skips
  comments (found while testing macro modules).
