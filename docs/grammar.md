# Tessera Grammar (normative)

This is the normative grammar for Tessera as implemented by the `tess` front end
(`src/lexer.cpp`, `src/parser.cpp`, `src/Token.cpp`, `src/Expression.cpp`,
`src/Statement.cpp`, `src/Declaration.cpp`, `src/sugar.cpp`). Both CMake selfhost stages share this front end. The independent bootstrap lexer
(`src/native_runtime/lexer_runtime.inc`) aims to mirror the lexical grammar, but
its Unicode identifier handling is not yet equivalent. `docs/syntax.md` is the tutorial companion; where the
two differ, *this file* is authoritative.

See the [grammar test index](grammar-coverage.md) for fixtures and parser coverage.

## Notation

EBNF-ish: `A B` = sequence, `A | B` = alternative, `[A]` = optional, `{A}` =
zero-or-more, `(A)` = grouping, `'x'` = literal token, `« … »` = prose
constraint. Terminals are the token kinds produced by the lexer.
`any` is a source character, `any-but-newline` excludes line breaks, and
`byte` is one byte. Within a literal, `char` excludes its closing delimiter
and an escape introducer where escapes are enabled. A macro `separator`
is a single token between repetitions.

---

## 1. Lexical grammar

```
token        = keyword | identifier | literal | operator | comment ;
whitespace   = ' ' | '\t' | '\r' | '\n' | '\v' | '\f' ;                 (* skipped, not significant *)
comment      = '//' { any-but-newline }
             | '/*' { any } '*/' ;                          (* skipped *)
shebang      = '#!' { any-but-newline } ;                   (* first line of a file only; skipped *)
```

### 1.1 Identifiers and keywords

```
identifier   = (ascii-letter | '_' | unicode-code-point)
               { ascii-letter | digit | '_' | unicode-code-point } ;   (* not a keyword *)
ascii-letter = 'A'..'Z' | 'a'..'z' ;
digit        = '0'..'9' ;
hex          = digit | 'a'..'f' | 'A'..'F' ;
bin          = '0' | '1' ;
oct          = '0'..'7' ;
unicode-code-point = « non-ASCII UTF-8 scalar outside the two operator ranges below » ;
keyword      = « a reserved spelling below other than the two Boolean literals » ;
```

`unicode-code-point` is any non-ASCII Unicode code point in valid UTF-8 source
except U+2200–U+22FF and U+2A00–U+2AFF, which are operator characters.
It may appear at the start or anywhere else in an identifier; the lexer does not
restrict it to a particular script. Thus names may use Hangul, kana, Han characters,
and other non-ASCII characters. This rule applies wherever the grammar uses
`identifier` (variables, parameters, functions, types, enum variants, fields,
properties, methods, and import aliases). ASCII keywords remain reserved.

**Reserved keywords** (cannot be identifiers):

```
case class def else extends false for if import match new null object
operator override return struct super this true val var while
to until and or xor
map pmap reduce preduce filter
external inline constexpr template typename mut box unsafe unatomic
        async await go
        build break continue enum
molecule cfd ode protein
```

`true` and `false` produce Boolean literals. `inline` and `null` are reserved
without an expression production. `_` lexes as an identifier.

Everything else is a free identifier. Some identifiers act as words only in
one position and stay usable as names elsewhere: `interface` and `implements`
(§2), `region` and `access` after `unsafe` (§2, §4),
`requires ensures decreases invariant` (contracts),
`effects cost memory parallelizable` (function metadata), `cpu simd openmp gpu`
(policies), and the operator words of §5 (`is in notin subset superset
properSubset properSuperset union diff without symdiff intersect inner outer
tensor div mod implies iff`). The physics-DSL *body* words
(`atom bond at steps dt temperature grid viscosity velocity euler from step
lattice spacing chain mcmc`) are **contextual**: reserved only inside a
`molecule`/`cfd`/`ode`/`protein` block (matched via `Parser::matchWord`), and
ordinary identifiers everywhere else.

### 1.2 Literals

```
literal      = int-lit | decimal-lit | exp-lit | float-lit | char-lit | string-lit
             | regex-lit | bool-lit ;
int-lit      = dec-int | ('0x'|'0X') hex { hex } | ('0b'|'0B') bin { bin } | ('0o'|'0O') oct { oct } ;
dec-int      = digit { digit } ;                            (* arbitrary length; Nat targets read it exactly *)
decimal-lit  = digit { digit } '.' { digit } ;          (* a Double *)
exp-lit      = ( decimal-lit | dec-int ) ('e'|'E') ['+'|'-'] digit { digit } ;   (* a Double *)
float-lit    = ( decimal-lit | exp-lit ) ( 'f' | 'F' ) ;      (* a Float: 1.5f *)
escape       = 'n' | 'r' | 't' | '0' | '\' | '"' | « other escaped character preserved by the lexer » ;
char-lit     = "'" ( byte | '\' byte ) "'" ;
string-lit   = '"' { char | '\' escape | interpolation } '"'
             | ('u'|'U') '"' { char | '\' escape } '"' ;
interpolation= '${' expr [ ':' format-spec ] '}' ;          (* plain strings only; '\${' is a literal '${' *)
format-spec  = [ [ char ] ( '<' | '>' | '^' ) ] [ '+' | ' ' ] { digit } [ '.' digit { digit } ]
               [ 'd' | 'x' | 'X' | 'o' | 'b' | 'f' | 'F' | 'e' | 'E' | 'g' | 'G' | 'r' | 's' | '%' ] ;
regex-lit    = ('r'|'R') '"' { char } '"' ;                        (* used by `match` patterns *)
bool-lit     = 'true' | 'false' ;
```

Scalar integers with a leading zero and only octal digits use legacy octal
notation (`052` is 42). The unprefixed forms `08` and `009` are decimal.
Explicit radix prefixes require at least one valid digit. Exponents require
digits after the optional sign. A dot before a member name belongs to the
member access, and `..` starts a range. Plain strings interpolate, `u` and
`U` decode escapes without interpolation, and `r` and `R` preserve raw text.

### 1.3 Operators

Canonical operator set (maximal-munch: longest match wins). Mirrored in both
lexers — see `src/lexer.cpp:initializeOperators` and
`native_runtime/lexer_runtime.inc`.

```
operator     = assignment | arithmetic | comparison | bitwise | pipeline | increment
             | punct | arrows | attribute-open | spec-block | latex | misc | coalesce
             | logical | « one Unicode math operator » ;
assignment   = '=' | '+=' | '-=' | '*=' | '/=' | '%=' | '**=' | '<<=' | '>>=' | '&=' | '|=' | '^=' | '<-' ;
arithmetic   = '+' | '-' | '*' | '/' | '%' | '**' ;          (* '**' = power *)
comparison   = '==' | '!=' | '<' | '>' | '<=' | '>=' ;
bitwise      = '&' | '|' | '^' | '~' | '<<' | '>>' ;
pipeline     = '>>|' | '<<|' ;                              (* x >>| f(a) tries f(x, a), then x.f(a). Tuple literals expand into positional arguments. *)
increment    = '++' | '--' ;
borrow/move  = '&' | '<-' ;                                  (* '&mut' = '&' 'mut' *)
punct        = ':' | '..' | '.' | ',' | ';' | '(' | ')' | '{' | '}' | '[' | ']' ;
arrows       = '->' | '=>' ;                                 (* '->' lambda body / '=>' match-arm & fn-type *)
attribute-open = '[@' ;
spec-block   = '[%' | '%]' ;                                 (* specification only: tess --verify, never compiled *)
latex        = '$' | '$$' | '\' ;
misc         = '!' | '#' | '@' | "'" | '<:' | '<%' | '>:' | '?' ;          (* '?' = postfix try; "'" = derivative; see 5 *)
coalesce     = '??' ;                                        (* Option/Result fallback, see 5 *)
logical      = '&&' | '||' ;                                 (* spellings of the keywords and / or *)
```

Note: boolean logic uses the keywords `and` / `or` / `xor`; `&&` and `||` are
the same as `and` and `or`. `&` / `|` are bitwise.

A decimal literal is a `Double`. Where a `Float` is expected (a `Float` variable,
parameter, return value or the other operand of a `Float`), a literal expression
is evaluated as a `Float`; `1.5f` is a `Float` anywhere.

---

## 2. Program and declarations

For the semantics of `constexpr def`, `constexpr val`, and `constexpr(expr)`,
see [constant evaluation](syntax.md#constant-evaluation). The four `extra`
clauses are optional [function metadata](syntax.md#optional-function-metadata).
Each may occur once on a function or method with a body, outside contract blocks.

```
program      = { top-item } ;
top-item     = ';'
             | precedence-decl | operator-decl
             | macro-def | typed-def | macro-call | macro-attribute top-item | macro-import
             | template-decl | enum-decl | interface-decl | spec-decls | region-decl
             | ( 'public' | 'private' ) function            (* file-level only, modifier, def and name on one line, see module-api.md *)
             | import | [ attribute ] modifiers ( class | struct | object | function )
             | 'constexpr' ( 'val' | 'var' ) var-decl terminator
             | statement ;                                  (* top-level statements are allowed *)
modifiers    = 'constexpr' | [ 'external' ] [ 'async' ] [ 'unsafe' ] ;
                                                            (* constexpr, async and unsafe apply to functions here. *)

region-decl  = 'unsafe' 'region' identifier '=' 'std' '.' 'memory' '.' ( 'mmio' | 'ram' )
               '(' int-lit ',' int-lit ',' region-width ',' region-mode ')' ';' ;
region-width = 'ui8' | 'ui16' | 'ui32' | 'ui64' ;
region-mode  = 'ro' | 'wo' | 'rw' ;

precedence-decl = 'precedencegroup' identifier '{' { group-field ';' } '}' ;
group-field  = ( 'higherThan' | 'lowerThan' ) ':' identifier { ',' identifier }
             | 'associativity' ':' ( 'left' | 'right' | 'none' ) ;
operator-decl = 'infix' 'operator' symbol ':' identifier ';'
             | ( 'prefix' | 'postfix' ) 'operator' symbol ';' ;
symbol       = operator-char { operator-char } ;
operator-char = ? one of +-*/%&|^~!=<>@ or U+2200–U+22FF or U+2A00–U+2AFF ? ;

import       = 'import' ( string-lit | dotted-name ) [ '=' identifier ] [ ';' ] ;
               (* import std.io ;  import std.dataframe = df ;  import "util.t" ;  see LANGUAGE_SPEC.md 1.1 *)
               (* expanded line by line before parsing: each import on its own line *)
dotted-name  = identifier { '.' identifier } ;
attribute    = attribute-open attr-expr ']' ;                         (* [@DllImport("m","cos")], [@Intrinsic] *)
attr-expr    = member-name [ '(' [ call-arg { ',' call-arg } ] ')' ] ;
                                                            (* one attribute per declaration *)

function     = 'def' function-rest ;
function-rest= fn-name '(' [ params ] ')' [ ':' type ]
               { contract | extra | fn-spec } fn-body ;
                                                            (* no ': type' -> Unit *)
contract     = ( 'requires' | 'ensures' | 'decreases' ) [ identifier ':' ] pipeline-expr ;
                                                            (* contextual words; see LANGUAGE_SPEC.md 12 *)
extra        = 'effects' '{' [ identifier { ',' identifier } ] '}'
             | ( 'cost' | 'memory' ) 'O' '(' cost-sum ')'
             | 'parallelizable' ;
cost-sum     = cost-product { '+' cost-product } ;
cost-product = cost-atom { '*' cost-atom } ;
cost-atom    = identifier | dec-int | '(' cost-sum ')' ;
fn-name      = member-name | 'operator' operator ;        (* a keyword may name a method: def filter(...) *)
                                                            (* operator - / + / ! / ~ with no parameters overloads the unary form *)
member-name  = identifier | keyword ;                      (* after '.' or 'def' only *)
fn-body      = block | '=' expr ;                            (* block form or expression body *)
                                                            (* 'external def' has no body; end it with ';' *)
params       = param { ',' param } ;
param        = identifier ':' type [ '=' expr ] ;           (* a default: evaluated at each call that omits it;
                                                               parameters after one with a default need one too *)

class        = [ 'partial' ] 'class' identifier [ ctor ] [ 'extends' dotted-name ] [ implements ] ( class-body | [ ';' ] ) ;
struct       = [ 'partial' ] 'struct' identifier [ ctor ] [ struct-base ] [ implements ] ( class-body | [ ';' ] ) ;
                                                            (* 'external class' / 'external struct' have no body *)
ctor         = '(' [ ctor-field { ',' ctor-field } ] ')' ;
ctor-field   = [ 'val' | 'var' ] param ;
struct-base  = 'extends' dotted-name [ '(' [ parent-arg { ',' parent-arg } ] ')' ] ;
parent-arg   = identifier '=' expr ;
implements   = 'implements' identifier { ',' identifier } ;   (* contextual word *)
object       = 'object' identifier ( block | '=' ( block | expr ) ) ;
                                                            (* external object declarations omit the body *)
class-body   = '{' { member [ ';' ] } '}' ;
member       = field | method | class | struct | macro-call ;
field        = ( 'val' | 'var' ) var-decl | 'val' identifier ':' type ;
method       = [ 'override' ] function ;                    (* no other modifier on a method *)

template-decl= 'template' '<' tparam { ',' tparam } '>' ( function | class | struct ) ;
tparam       = ( 'typename' | 'class' ) identifier [ ':' identifier { '+' identifier } ]
                                                            (* type parameter, optionally bounded by interfaces *)
             | int-type identifier ;                        (* non-type, e.g. Int N *)
int-type     = 'Int' | 'Long' | 'Short' | 'Byte' | 'Boolean' | 'Bool' | 'bool' | fixed-int ;

enum-decl    = 'enum' identifier [ '<' [ 'typename' ] identifier { ',' [ 'typename' ] identifier } '>' ]
               [ implements ] '{' { variant | ',' | ';' } { method | ';' } '}' ;
                                                            (* separators between variants are optional *)
variant      = identifier [ '(' [ params ] ')' ] ;          (* Circle(radius: Double), Empty *)

interface-decl = 'interface' identifier '{' { 'def' fn-name '(' [ params ] ')' [ ':' type ]
                 { contract } [ fn-body ] | ';' } '}' ;
                                                            (* `interface` is a word only before a name and '{';
                                                               a body is a default *)
```

A region declaration requires a direct `import std.memory;` in its source
file. The two integer literals give the base address and length in bytes.
Region operations use ordinary member-call syntax. See
[absolute memory access](syntax.md#absolute-memory-access) for examples.

The native entry point takes either no parameters (`def main(): Int`) or one
argument array (`def main(args: Array[String]): Int`). The array excludes the
executable name and is empty when no arguments are passed.

At the top level, `partial` before `class` or `struct` merges parts from the entry
file and its transitive imports. Each part requires a braced body, the same kind
and name, and matching template parameters before `partial`, if any. No part may
be `external`. At most one part supplies the constructor, base, interfaces and
fields. The others add methods. Method signatures must be unique across parts.

### 2.1 Macros

```
macro-def    = 'macro' identifier '{' { macro-rule [ ';' ] } '}' ;
                                                            (* top level only; `macro` is a word only before a
                                                               name and '{'; collected before parsing, so a macro
                                                               may be used before its definition *)
typed-def    = 'typed' 'macro' identifier '(' [ identifier { ',' identifier } ] ')'
               ( '{' typed-check { typed-check } '}'
               | [ ':' identifier ] '{' { typed-check } typed-yield { typed-yield } '}' ) ;
typed-call   = identifier '!' '(' [ expr { ',' expr } ] ')' ;
typed-check  = 'require' ( type-test | dimension '==' dimension ) ';' ;
type-test    = 'type' '(' identifier ')' '==' identifier ;
dimension    = 'dim' '(' identifier ',' dec-int ')' ;
typed-yield  = [ 'when' ( type-test | 'known' '(' identifier ')' ) ] 'yield' expr ';' ;
macro-rule   = delimited '=>' delimited ;                   (* pattern => body; first matching rule wins *)
delimited    = '(' { tt } ')' | '[' { tt } ']' | '{' { tt } '}' ;
tt           = delimited | token ;                          (* any token except unbalanced delimiters *)
matcher      = '$' identifier ':' fragment                  (* in a pattern *)
             | '$' '(' { tt } ')' [ separator ] ( '*' | '+' | '?' )
             | '$$' ;                                       (* a literal '$' *)
fragment     = 'ident' | 'expr' | 'ty' | 'pat' | 'stmt' | 'block' | 'item' | 'literal' | 'tt' ;
                                                            (* expr may be followed only by ',' or ';', stmt by ';',
                                                               ty and pat by '=>' ',' '=' '|' ';' ':' '>' '{' '['
                                                               'if' 'in' *)
macro-call   = identifier '!' delimited ;                   (* identifier names a declarative or function-like
                                                               procedural macro, or a built-in: stringify concat
                                                               line column file compile_error ident_concat quote *)
macro-attribute = attribute-open identifier [ '(' { tt } ')' ] ']'    (* an attribute macro from `import macro` *)
                | attribute-open 'Derive' '(' identifier { ',' identifier } ')' ']' ;
macro-import = 'import' 'macro' ( string-lit | dotted-name ) [ ';' ] ;
```

The declaration determines how to parse `name!(...)`. A typed macro uses
`typed-call`, with positional expressions in parentheses. Its arguments are
type-checked before expansion. Other macros expand into tokens during parsing.

A checks-only body is a validator of type `Unit`. A result-producing body
places its checks before its yields. In a yield expression, `value(x)` reads
a known constant for parameter `x`. Guard it with `when known(x)` if the
argument may be a runtime value. The first matching yield wins.
See [typed expression macros](syntax.md#typed-expression-macros).

---

## 3. Types

```
type         = type-primary [ '?' ] ;
type-primary = borrow-type | box-type | pointer-type | fn-type | tuple-type | '(' type ')' | applied-type ;
borrow-type  = '&' [ 'mut' ] type ;
box-type     = 'box' type ;
pointer-type = 'unsafe' '*' type ;                          (* raw pointer, for unsafe code *)
fn-type      = '(' [ type { ',' type } ] ')' '=>' type ;
tuple-type   = '(' [ type ',' type { ',' type } ] ')' ;         (* multiple-return *)
applied-type = type-name [ generic-args ] ;
generic-args = '<' type-arg { ',' type-arg } '>'            (* Tensor<Double,3,3> *)
             | '[' type ']' ;                               (* Vector[Int], Matrix[Double]: one argument *)
type-arg     = type | int-lit | decimal-lit | exp-lit | float-lit | bool-lit | tensor-dim ;
tensor-dim   = ':' identifier ;                            (* Tensor axes only; identifier begins with '_' and
                                                               has at least two characters *)
fixed-int    = 'i8' | 'i16' | 'i32' | 'i64' | 'i128' | 'i256' | 'i512' | 'i1024'
             | 'ui8' | 'ui16' | 'ui32' | 'ui64' | 'ui128' | 'ui256' | 'ui512' | 'ui1024' ;
type-name    = int-type | 'Integer' | 'Natural' | 'Double' | 'Float' | 'Real'
             | 'Char' | 'String' | 'Unit' | 'Void'
             | 'Nat' | 'Tensor' | 'Vector' | 'Matrix' | 'Array' | 'Shared' | 'Weak' | 'Dict' | 'Set'
             | 'Option' | 'Result' | 'Future' | dotted-name ;
```

A trailing `?` wraps a type in `Option`. An angle argument starting with
`&`, `box` or `unsafe` needs grouping, for example `Array<(&Int)>`.
The single-argument square form accepts `Array[&Int]` directly.
A typed field without an initializer is supplied by the constructor.
In nested type arguments the closing `>>` is read as two `>`.

The suffix of a [fixed-width integer](../LANGUAGE_SPEC.md#5-fixed-width-integers-and-booleans)
gives its bit width. The prefix `i` means signed and `ui` means unsigned.
The type `bool` is an alias for `Bool`.

`Nat` is an arbitrary-precision integer (reference type). `struct`/value types are
Copy; reference `class`, arrays, `box T`, `Shared`/`Weak` are owned (move-checked).
The `tensor-dim` form is valid in the axis positions of a direct `Tensor` parameter
or return type in a top-level function. A borrow of a tensor can use the same form.

See [named axis checks](named-runtime.md). The existing borrow and indexing
productions also express [local read-only tensor views](syntax.md#read-only-tensor-views) as
`val v = &m[:, 1];`. The builtin `addAxis(m, bias, 1)` uses ordinary call
syntax. [Field reflection](reflection.md) uses the existing derive syntax.

---

## 4. Statements

```
statement    = macro-call terminator | ghost-block
             | decl-stmt | let-else | destructure | if-stmt | while-stmt | for-stmt
             | return-stmt | loop-control | comprehension | unsafe-stmt | 'unatomic' block
             | 'def' function-rest | object | expr-stmt ;
                                                            (* 'def' inside a block declares a nested function *)
loop-control = ( 'break' | 'continue' ) terminator ;        (* inside while/for only *)
terminator   = [ ';' ] ;                                    (* see §7 *)
unsafe-stmt  = 'unsafe' 'def' function-rest | 'unsafe' block
             | 'unsafe' 'access' '(' identifier ')' block ;
                                                            (* 'unatomic' { ... } is parsed and has no effect *)

decl-stmt    = [ 'constexpr' ] ( 'val' | 'var' ) var-decl terminator
             | 'val' identifier ':' type terminator ;
latex-name   = « LaTeX math that resolves to one identifier » ;
var-decl     = ( identifier | '$' latex-name '$' ) [ ':' type ] '=' expr ;
                                                            (* the initializer is required; no ':' type ->
                                                               the type of expr; `val $\alpha$ = 0.5;` binds
                                                               the name a formula uses *)
let-else     = 'val' variant-pattern '=' expr 'else' block terminator ;
variant-pattern = identifier [ '.' identifier ] '(' pattern { ',' pattern } ')' | identifier '.' identifier ;
                                                            (* the else block must end with return, break or
                                                               continue; the bindings are in scope for the
                                                               rest of the block *)
destructure  = identifier ',' identifier { ',' identifier } '=' expr terminator ;
                                                            (* a, b, c = f(): binds the tuple components;
                                                               `_` ignores one *)

if-stmt      = ( 'if' [ 'constexpr' ] | 'constexpr' 'if' ) '(' expr ')' block [ 'else' ( block | if-stmt ) ] ;
while-stmt   = 'while' '(' expr ')' loop-specs block ;
for-stmt     = 'for' '(' [ identifier ',' ] identifier '<-' for-source ')' loop-specs block ;
                                                            (* `k, v <- d`: key and value of a Dict *)
for-source   = expr [ ( 'to' | 'until' ) expr ]             (* an array, a Dict, a Set, or a range:
                                                               'to' inclusive, 'until' exclusive *)
             | identifier '.' 'between' '(' expr ',' expr ')' [ '.' 'withoutTrivia' '(' ')' ] ;
                                                            (* token range; needs `text, ordinal <-` *)
loop-specs   = { loop-spec | '[%' { loop-spec [ ';' ] } '%]' } ;
loop-spec    = ( 'invariant' | 'decreases' ) [ identifier ':' ] pipeline-expr ;
                                                            (* checked by tess --verify only *)
spec-decls   = '[%' { ( 'def' | 'lemma' ) fn-name '(' [ params ] ')' [ ':' type ] { contract | fn-spec } fn-body } '%]' ;
                                                            (* top level: specification functions and lemmas *)
fn-spec      = '[%' { contract [ ';' ] | 'def' fn-name '(' [ params ] ')' [ ':' type ] { contract | fn-spec } fn-body } '%]' ;
ghost-block  = '[%' { statement } '%]' ;                     (* a statement: ghost code for tess --verify *)
return-stmt  = 'return' ( ';' | expr { ',' expr } terminator ) ;   (* multiple values → tuple *)

comprehension= ( 'map' | 'filter' ) '(' identifier '<-' expr ')' block
             | 'pmap' '(' [ policy ',' ] identifier '<-' expr ')' block
             | 'reduce' '(' identifier '<-' expr ',' expr ')' block
             | 'preduce' '(' policy ',' identifier ',' identifier '<-' expr ',' expr ')' block ;
                                                            (* preduce(policy, acc, x <- xs, init) *)
policy       = 'cpu' | 'simd' | 'openmp' | 'gpu' ;           (* contextual *)

expr-stmt    = expr terminator ;                            (* assert(c[, msg]) is a checked builtin *)
block        = '{' { statement } '}' ;
```

A range (`to`/`until`) is written only in a `for` header; there is no `step`.
Comprehensions and DSL blocks are also expressions (§5).

---

## 5. Expressions (by precedence, lowest → highest)

The productions below show the built-in levels. File-level `infix operator`
declarations extend the arithmetic levels `Shift`, `Addition` and
`Multiplication` or introduce a group ordered relative to them. A declared
prefix symbol extends `unary-expr`, and a declared postfix symbol extends
the suffixes of `postfix-expr`. See [global and custom operators](../LANGUAGE_SPEC.md#global-and-custom-operators)
for overload selection, grouping and examples.

Recursive-descent cascade in `Expression.cpp` and `sugar.cpp`. Each level is
left-associative unless noted.

```
expr         = coalesce-expr [ assignment expr ]           (* right-assoc; a**=b is a = a ** b *)
             | coalesce-expr 'match' '{' { match-arm } '}' ;
coalesce-expr= pipeline-expr [ '??' coalesce-expr ] ;       (* right-assoc; the right side runs only
                                                               for None/Err *)
pipeline-expr= ( or-expr | collection-stage '<<|' or-expr )
               { '>>|' ( or-expr | collection-stage ) | '<<|' or-expr } ;
collection-stage = ( 'map' | 'filter' ) '(' expr ')' ;
or-expr      = and-expr { ( 'or' | 'implies' ) and-expr } ;
and-expr     = bitor-expr { 'and' bitor-expr } ;
bitor-expr   = xor-expr { '|' xor-expr } ;
xor-expr     = bitand-expr { ( 'xor' | '^' ) bitand-expr } ;
bitand-expr  = equality-expr { '&' equality-expr } ;
equality-expr= compare-expr { ( '==' | '!=' | 'iff' ) compare-expr
                            | 'is' pattern { '|' pattern } } ;
compare-expr = shift-expr ordering shift-expr ordering shift-expr { ordering shift-expr }
                                                            (* chain: `a < b <= c` = `a < b and b <= c`,
                                                               b evaluated once; only < <= or only > >= *)
             | shift-expr { ( ordering | 'in' | 'notin' | 'subset' | 'superset'
                            | 'properSubset' | 'properSuperset' ) shift-expr } ;
ordering     = '<' | '<=' | '>' | '>=' ;
shift-expr   = add-expr { ( '<<' | '>>' ) add-expr } ;
add-expr     = mul-expr { ( '+' | '-' | 'union' | 'diff' | 'without' | 'symdiff' ) mul-expr } ;
mul-expr     = prefix-expr { ( '*' | '/' | '%' | '**' | '@' | 'inner' | 'outer' | 'tensor'
                             | 'intersect' | 'div' | 'mod' ) prefix-expr } ;
                                                            (* '**' is left-assoc at this level:
                                                               2 ** 3 ** 2 = (2 ** 3) ** 2 *)
prefix-expr  = ( '++' | '--' | '<-' | '&' [ 'mut' ] | 'await' ) prefix-expr
             | ( 'async' | 'go' ) prefix-expr               (* operand must be a call f(...) *)
             | postfix-expr ;
postfix-expr = unary-expr { '.' member-name [ call-args ] | '[' index-list ']' | '++' | '--' | '?' } ;
                                                            (* `e?`: the Some/Ok payload, or return the None/Err *)
unary-expr   = ( '-' | '+' | '*' | '~' | '!' ) postfix-expr | primary ;
                                                            (* the operand takes its postfix chain:
                                                               !s.f() = !(s.f()), -a[i] = -(a[i]);
                                                               -2 ** 2 = (-2) ** 2 *)
call-args    = '(' [ call-arg { ',' call-arg } ] ')' ;
call-arg     = [ identifier '=' ] expr ;                     (* `name = value`: a named argument; positional ones come first *)
index-list   = index { ',' index } ;
index        = expr | [ expr ] ':' [ expr ] [ ':' [ expr ] ] ;  (* Fortran section t[i:j:k], t[:] *)

primary      = literal | '_' | 'constexpr' '(' expr ')'
             | macro-call | typed-call | token-test
             | path [ call-args ] | identifier derivative
             | identifier '<' type-arg { ',' type-arg } '>' call-args       (* explicit template call: f<Int>(x) *)
             | identifier '<' type-arg { ',' type-arg } '>' '.' identifier [ call-args ]
                                                            (* Option<Int>.None: a variant of a generic enum *)
             | '(' expr ')' | '(' expr ',' expr { ',' expr } ')'           (* grouping, tuple *)
             | new-expr | stack-tensor-new
             | 'build' '{' { expr [ ';' ] } '}'
             | lambda | if-expr | block | array-lit | dict-lit | set-lit | latex-math
             | comprehension | dsl-entry ;
token-test   = 'token' '(' expr ',' expr ')' 'is' token-kind '(' string-lit ')' ;
token-kind   = 'identifier' | 'keyword' | 'operator' | 'string' | 'integer' | 'comment' ;
path         = ( identifier | 'this' | 'super' | 'box' ) { '.' member-name } ;
derivative   = "'" [ "'" ] '(' expr ')' ;                    (* f'(x), f''(x): numeric 1st/2nd derivative *)
new-expr     = 'new' identifier [ '<' type-arg { ',' type-arg } '>' ]
               ( call-args | '[' [ expr { ',' expr } ] ']' | (* nothing *) ) ;
                                                            (* new Box<Int>(x), new Int[n], new Int[r, c] *)
stack-tensor-new = 'Tensor' '<' type { ',' extent } '>' call-args ;
extent       = int-lit | identifier ;                       (* new Tensor<...> takes the same extents *)
lambda       = '[' [ captures ] ']' '(' [ lambda-params ] ')' '->' block
             | '(' [ lambda-params ] ')' '->' ( block | expr ) ;
                                                            (* short form: captures by value; assigning a
                                                               captured variable is an error *)
captures     = '&' | '=' | identifier { ',' identifier } ;
lambda-params= identifier [ ':' type ] { ',' identifier [ ':' type ] } ;
array-lit    = '[' [ expr ( '..' expr | { ',' expr } ) ] ']' ;
dict-lit     = '{' [ expr ':' expr { ',' expr ':' expr } [ ',' ] ] '}' ;
                                                            (* Dict<K, V>; see below *)
set-lit      = '{' expr ',' [ expr { ',' expr } [ ',' ] ] '}' ;   (* Set<T>; at least one ',' *)
if-expr      = if-stmt ;                                    (* its value is the value of the branch taken *)
latex-math   = '$' … '$' | '$$' … '$$' ;                     (* inline LaTeX-math evaluated to a value *)
dsl-entry    = 'molecule' [ identifier ] '{' { molecule-item [ ';' ] } '}'
             | 'cfd' [ identifier ] '{' { cfd-item [ ';' ] } '}'
             | 'protein' [ identifier ] '{' { protein-item [ ';' ] } '}'
             | 'ode' 'euler' identifier 'from' '(' primary ',' primary ')' 'step' primary 'steps' primary ;
molecule-item= 'atom' [ identifier ] [ 'at' '(' expr ',' expr ',' expr ')' ]
             | 'lattice' int-lit 'x' int-lit [ 'spacing' primary ]
             | 'bond' expr [ ',' ] expr | ( 'steps' | 'dt' | 'temperature' ) expr ;
cfd-item     = 'grid' expr ( 'x' | ',' ) expr | ( 'steps' | 'dt' | 'viscosity' | 'velocity' ) expr ;
protein-item = 'chain' string-lit | 'mcmc' 'steps' primary | 'temperature' primary ;
```

The assignment forms (`=`, `<-`, compound) take any l-value on the left: a name, a
member chain `a.b.c`, or an indexed element or section `t[i, j]`, `row[0:3]`.

A `{` in expression position starts a `dict-lit` when its first top-level item is `key: value`
(a `:` before any `;`, `=`, `->`, or the closing `}`), or when it is an empty `{}` used as a
value (after `=`, `(`, `,`, `:`, `[`, `<-`, or `return`); otherwise it is a block. The literal's
type is `Dict<K, V>`, with `K` and `V` the common types of its keys and values, or the declared
type when it initializes an annotated declaration.

LaTeX accepts juxtaposition (`A B`), transpose (`A^{\top}`), tensor product
(`A \otimes B`), elementwise product (`A \odot B`), named gradient calls
(`\nabla_{w} loss(w, ids)`), `x[i,j]`, `\operatorname{f}(&x, y)` and ordered
`\forall_{i<m,j<n}{z[i,j] = x[i,j] + y[i,j]}` statements.
The body accepts local `val` bindings and indexed assignments separated by
`;` with an optional trailing `;`. At least one assignment is required.
An assignment may be prefixed with `if (condition)`. Statements run in
order for each index tuple.
See [tensor expressions](../LANGUAGE_SPEC.md#tensor-expressions-in-latex).
Standalone `$xn = x - mu$;` assigns to a variable, with row or column
broadcasting for compatible tensor operands. Indexed targets also work.
In value expressions `=` denotes equality. The commands `\leq`, `\geq`
and `\neq` denote `<=`, `>=` and `!=`. Groups must close with a matching
delimiter. Both limits of `\sum`, `\prod` and `\int` are required and may
appear in either order. The lower limit of a sum or product binds a name
as in `$\sum_{i=1}^{3} i$`.

In `[n .. m]` the separator `..` takes precedence over a decimal point, so `[0..2]`
produces `[0, 1, 2]`. Both bounds must be `Int` expressions. The array is empty when `n > m`.

`new T[]` allocates a zero-length array just like `new T[0]`.

An empty array literal `[]` requires an expected array type. Both
`val names: Array[String] = [];` and `def emptyInts(): Array[Int] { return []; }`
produce zero-length arrays. In `val names = [];` the element type cannot be inferred.

A `{` that is not a `dict-lit` starts a `set-lit` when its top-level items are separated by commas
and no `:`, `;`, `=`, `<-` or `->` appears at the top level (so `{x}` is a block, `{x,}` a set). An
empty `{}` is a set when the declaration or assignment target has type `Set<T>`.

Token-processing sugar is intended for the self-hosted compiler:

```csec
for (text, ordinal <- tokens.between(start, end).withoutTrivia()) { ... }
if (token(tokens, ordinal) is keyword("if")) { ... }
```

The token test accepts `identifier`, `keyword`, `operator`, `string`, `integer`, and
`comment` followed by a parenthesized string literal.
The loop lowers to an ordinal range loop and binds `text` to the current token
text.  The pattern expression lowers to the native token-kind/text predicate.

`build { ... }` concatenates its expression segments into a `String`.  A string
literal may embed any expression as `${expr}`, optionally followed by a format
spec: `"${x:.3f}"`, `"${n:05d}"`, `"${name:>10}"`. It is equivalent to string
concatenation that starts from the literal's first fragment, so `"${a}${b}"` is
always a `String`.

### 5.0 Pattern tests and comparison chains

`e is P` is a `Bool`. In an `if` condition, `e is P` may be joined to other
conditions with `and`; the names `P` binds are in scope in the conditions to
its right and in the `then` block:

```csec
if (shape is Rect(w, h) and w == h) { ... } else { ... }
```

An ordering operator (`< <= > >=`) is not defined for `Bool`, so `0 <= i < n`
always means the chain.

### 5.1 `match`

```
match-expr   = coalesce-expr 'match' '{' { match-arm } '}' ;   (* the lowest level of expr *)
match-arm    = 'case' pattern { '|' pattern } [ 'if' pipeline-expr ] '=>' arm-body ;
arm-body     = expr terminator | return-stmt | loop-control | decl-stmt | let-else
             | destructure | while-stmt | for-stmt | unsafe-stmt | 'unatomic' block
             | 'def' function-rest | object ;
pattern      = '_' | literal | '-' ( dec-int | decimal-lit | exp-lit | float-lit ) | identifier
             | [ identifier '.' ] identifier [ '(' pattern { ',' pattern } ')' ] ;   (* enum variants *)
```

A `match` cannot be an operand: write `(x match { ... }) + 1`.

A single statement after `=>` has its own block scope. Use a braced block
for multiple statements. Inside a loop, an arm can use `break` or `continue`.
An arm that always returns from the enclosing function contributes no type
to the match result. Here the match produces a `String` on the only path
that reaches the assignment.

```tessera
def score(n: Int): Int {
    val label: String = n match {
        case 0 => return 10;
        case _ => "ok"
    };
    if (label == "ok") { return 30; }
    return 0;
}
```

On an enum value an identifier is a variant name or binds the value; a match on an
enum must handle every variant (also inside nested patterns) unless it has a
`case _`. Patterns joined with `|` bind no variables. A value no case matches stops
the program.

---

## 6. Ownership sigils (summary)

```
move         = '<-' expr ;      (* consumes the named owned value *)
borrow       = '&' [ 'mut' ] expr ;   (* temporary reference; auto-derefs on '.', '[]', method call *)
```

Move/borrow are enforced by the type checker (strict by default; see
`docs/memory-model-design.md`).

---

## 7. Statement terminators

**Rule:** a statement is terminated by `;`. The parser is currently *tolerant* —
the terminator is consumed with `match(';')`, not `expect(';')`, so a program may
omit it where the next token unambiguously begins a new statement. New code
should include `;`; the tolerance exists for the REPL-style and generated inputs
and should not be relied upon. Blocks (`{ … }`) do not require a trailing `;`.
A bare `return;`, precedence group fields and operator declarations require
the semicolon. A deferred `val x: T;` needs exactly one assignment on every
path before use. Function-typed deferred bindings require
`--experimental-deferred-lambda`.

---

## 8. Known deviations / open items

- Member-access l-values of any depth are first-class `AccessFieldNode` chains
  (`a.b.c = …`, `a.b.c += …`, `this.n = …`, and `super.n = …`).
- `&&` / `||` are the keywords `and` / `or`. `and` binds looser than the bitwise
  `|`, `^`, `&`, and `xor` sits at the level of `^`.
- `**` shares the level of `*` and groups to the left (`2 ** 3 ** 2` is 64), and a
  prefix `-` binds tighter (`-2 ** 2` is 4). Parenthesize when the order matters.
- A declaration carries at most one attribute; `[@A] [@B] def ...` is a parse error.
- `val a, b = f()` is not accepted; write `a, b = f()`.
- `inline` and `unatomic` are reserved; `unatomic { ... }` parses as a plain block.
- A `struct` gets a `copy(field = value, ...)` method when the program calls a method named `copy` and
  the struct declares none: each constructor parameter defaults to the receiver's value. The
  receiver must be a named value (`p.copy(x = 1)`, not `make().copy(x = 1)`).
- A parameter shadows a field of the same name inside a method.
- The independent bootstrap implements a subset of this native grammar. See
  [self-hosted compiler support](../LANGUAGE_SPEC.md#5-self-hosted-compiler-support)
  for the supported features and restrictions.
