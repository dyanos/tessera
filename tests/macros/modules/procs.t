import std.macro;

[@Macro]
def sum(input: TokenStream): TokenStream {
    val n = input.parts(",");
    var out = tokens().int(0);
    for (i <- 0 until n) {
        out = out.op("+").op("(").append(input.part(",", i)).op(")");
    }
    return out;
}

[@Macro]
def makeTemp(input: TokenStream): TokenStream {
    val target = input.part(",", 0);
    val value = input.part(",", 1);
    return quote!(val tmp = #value; #target = #target + tmp;);
}

[@Macro]
def defineCaller(input: TokenStream): TokenStream {
    return tokens().keyword("val").callSiteIdent("exported").op("=").append(input).op(";");
}

[@Macro]
def failing(input: TokenStream): TokenStream {
    return input.error("bad input", 0);
}

[@AttributeMacro]
def twice(args: TokenStream, item: TokenStream): TokenStream {
    val name = item.slice(1, 2);
    return tokens().append(item).code("def ident_concat!(").append(name).code(", Twice)(): Int = ").append(name).code("() * ").append(args);
}

[@DeriveMacro("Describe")]
def deriveDescribe(item: TokenStream): TokenStream {
    val name = item.slice(1, 2);
    return tokens().code("def ident_concat!(").append(name).code(", Info)(): String = ").str(name.text(0));
}
