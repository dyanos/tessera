external def csec_token_builder_new(): Long;
external def csec_token_builder_append(builder: Long, kind: Char, text: String): Int;
external def csec_token_builder_finish(builder: Long): String;
external def csec_token_buffer_release(tokens: String): Void;

def main(): Int {
    val builder = csec_token_builder_new();
    csec_token_builder_append(builder, 'K', "val");
    csec_token_builder_append(builder, 'I', "a");
    csec_token_builder_append(builder, 'O', "=");
    csec_token_builder_append(builder, 'N', "7");
    csec_token_builder_append(builder, 'M', "note");
    csec_token_builder_append(builder, 'S', "hi");
    val tokens = csec_token_builder_finish(builder);
    var count = 0;
    for (text, i <- tokens.between(0, 6)) {
        if (token(tokens, i) is keyword("val")) { count += 1; }
        if (token(tokens, i) is identifier("a")) { count += 2; }
        if (token(tokens, i) is operator("=")) { count += 4; }
        if (token(tokens, i) is integer("7")) { count += 8; }
        if (token(tokens, i) is comment("note")) { count += 16; }
        if (token(tokens, i) is string("hi")) { count += 32; }
    }
    var significant = 0;
    for (text, i <- tokens.between(0, 6).withoutTrivia()) {
        significant += 1;
    }
    csec_token_buffer_release(tokens);
    if (count != 63) { return 1; }
    if (significant != 5) { return 2; }
    return 0;
}
