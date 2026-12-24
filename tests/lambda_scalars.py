def examples():
    types = [
        ("Byte", "99"),
        ("Short", "30123"),
        ("Int", "123456"),
        ("Long", "4294967311"),
        ("Char", "'Q'"),
        ("Boolean", "true"),
        ("Float", "2.5f"),
        ("Double", "2.5000000001"),
        ("String", '"abc"'),
    ]
    for kind, literal in types:
        for mode in ("argument", "capture"):
            parameter = f"x: {kind}" if mode == "argument" else ""
            argument = "source" if mode == "argument" else ""
            value = "x" if mode == "argument" else "source"
            condition = 'result.length == 3' if kind == "String" else f"result == {literal}"
            yield f"{mode}_{kind}", f"""
def main(): Int {{
    val source: {kind} = {literal};
    val f = [=]({parameter}) -> {{ return {value}; }};
    val result: {kind} = f({argument});
    if ({condition}) {{ return 7; }}
    return 2;
}}
""", 7
    yield "mixed_parameters", """
def main(): Int {
    val f = [=](a: Int, b: Double, c: String) -> {
        if (b > 1.25) { return a + c.length; }
        return 0;
    };
    return f(4, 1.5, "abc");
}
""", 7
    yield "mixed_environment", """
def main(): Int {
    val a: Int = 4;
    val b: Double = 1.5;
    val c: String = "abc";
    val f = [=]() -> {
        if (b > 1.25) { return a + c.length; }
        return 0;
    };
    return f();
}
""", 7
    yield "reference_double", """
def main(): Int {
    var a: Double = 0.5;
    val f = [&](x: Int) -> { if (a > 1.25) { return x; } return 2; };
    a = 2.5;
    return f(7);
}
""", 7
    yield "outer_parameter", """
def apply(n: Int): Int {
    val f = [=](x: Int) -> { return n + x; };
    return f(2);
}
def main(): Int { return apply(3); }
""", 5
    yield "shadowing", """
def main(): Int {
    val x = 8;
    val f = [=](n: Int) -> { val x = n + 1; return x; };
    return f(3);
}
""", 4
    yield "predicate_local", """
def main(): Int {
    val f = [=](a: Int) -> { val b = a + 1; return b > 1; };
    if (f(3)) { return 5; }
    return 2;
}
""", 5
