import std.macro;

[@DeriveMacro("Validate")]
def deriveValidate(item: TokenStream): TokenStream {
    val name = item.slice(1, 2);
    var out = tokens().code("def ident_concat!(").append(name).code(", Validate)(record: ").append(name).code("): String {");
    for (i <- 0 until item.fieldCount()) {
        if (item.fieldType(i) == "Int") {
            val field = item.fieldName(i);
            out = out.code("if (record.").ident(field).code(" < 0) { return ").str(field).code("; }");
        }
    }
    return out.code("return ").str("").code("; }");
}
