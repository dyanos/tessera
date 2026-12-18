import std.macro;

[@Macro]
def count(input: TokenStream): TokenStream = tokens().int(input.parts(","))

[@DeriveMacro("Named")]
def deriveNamed(item: TokenStream): TokenStream {
    val name = item.slice(1, 2);
    return tokens().code("def ident_concat!(").append(name).code(", Name)(): String = ").str(name.text(0));
}
