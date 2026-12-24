# std.macro

Use this module in a [procedural macro](../macros-design.md) implementation. The compiler binds `tess_ts_*` at expansion time. Token indices start at zero. Builder methods mutate the stream and return it for chaining. Use [field reflection](../reflection.md) only on the original struct item received by a derive macro.

[Standard library](README.md) · [Source](../../lib/std/macro.csec)

```tessera
import std.macro;

[@Macro]
def tokenCount(input: TokenStream): TokenStream {
    return tokens().int(input.len());
}
```

Save the macro as `count.t`. This sibling program prints `3`.

```tessera
import macro "count.t";

def main(): Int {
    println(tokenCount!(a + b));
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `def tokens(): TokenStream` | Create an empty token stream. |
| `def parseTokens(source: String): TokenStream` | Lex Tessera source into tokens. |

## Token kinds

| Signature | Behavior |
| --- | --- |
| `val TOK_KEYWORD: Int` | Keyword (0). |
| `val TOK_IDENT: Int` | Identifier (1). |
| `val TOK_INT: Int` | Integer (2). |
| `val TOK_FLOAT: Int` | Floating-point literal (3). |
| `val TOK_STRING: Int` | String (8). |
| `val TOK_CHAR: Int` | Character (10). |
| `val TOK_BOOL: Int` | Boolean (11). |
| `val TOK_OP: Int` | Operator (12). |

## TokenStream

| Signature | Behavior |
| --- | --- |
| `def fieldCount(): Int` | Count constructor fields followed by body fields. |
| `def fieldName(i: Int): String` | Read a field name. |
| `def fieldType(i: Int): String` | Read its type as text. |
| `structName()`, `parentName()`, `constructorCount()` | Read the declaration name, optional parent name and number of constructor fields. |
| `fieldHasType(i)`, `fieldIsMutable(i)`, `fieldHasDefault(i)` | Inspect explicit typing, mutability and initializers. |
| `fieldTypeName(i)`, `fieldTypeArgCount(i)`, `fieldTypeArg(i, index)` | Inspect the base name and direct type arguments. Indices start at zero. |
| `def len(): Int` | Count tokens. |
| `def isEmpty(): Boolean` | Test for zero tokens. |
| `def kind(i: Int): Int` | Read the token kind code. |
| `def text(i: Int): String` | Read token text. |
| `def line(i: Int): Int` | Read the source line. |
| `def isIdent(i: Int): Boolean` | Test for an identifier. |
| `def isOp(i: Int, op: String): Boolean` | Match an operator by spelling. |
| `def isInt(i: Int): Boolean` | Test for an integer literal. |
| `def isString(i: Int): Boolean` | Test for a string literal. |
| `def ident(name: String): TokenStream` | Append a hygienic identifier. |
| `def callSiteIdent(name: String): TokenStream` | Append an identifier resolved at the call site. |
| `def op(text: String): TokenStream` | Append an operator. |
| `def keyword(text: String): TokenStream` | Append a keyword. |
| `def int(value: Int): TokenStream` | Append an integer literal. |
| `def str(value: String): TokenStream` | Append a string literal. |
| `def token(src: TokenStream, i: Int): TokenStream` | Copy one token from src. |
| `def append(other: TokenStream): TokenStream` | Append every token from other. |
| `def code(source: String): TokenStream` | Lex and append source. |
| `def slice(start: Int, end: Int): TokenStream` | Copy the half-open interval [start, end). |
| `def parts(sep: String): Int` | Count parts split at top-level separators. |
| `def part(sep: String, index: Int): TokenStream` | Read one such part by index. |
| `def toString(): String` | Render the tokens as text. |
| `def error(message: String, at: Int): TokenStream` | Report a diagnostic at a token and return an empty stream. |
