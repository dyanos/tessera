import std.macro;

[@Macro]
def inspectParts(input: TokenStream): TokenStream {
    if (input.line(0) <= 0 or input.line(-1) != 0 or input.line(input.len()) != 0) {
        return input.error("invalid source line", 0);
    }
    if (input.kind(-1) != -1 or input.text(input.len()) != "") {
        return input.error("invalid token bounds", 0);
    }
    val head = input.part(",", 0);
    val tail = input.part(",", 1);
    if (input.parts(",") != 2 or !input.part(",", 2).isEmpty()) {
        return input.error("invalid split", 0);
    }
    val copy = tokens().token(head, -1).append(head).token(head, head.len());
    return tokens().str(copy.toString() + " / " + tail.toString());
}

[@DeriveMacro("Element")]
def deriveElement(item: TokenStream): TokenStream {
    val element = item.fieldTypeArg(0, 0);
    return tokens().keyword("def").callSiteIdent("firstElement").code("(): String = ").str(element);
}
