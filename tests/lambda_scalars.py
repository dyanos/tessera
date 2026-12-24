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
    yield "object_param", """
class Factor(n: Int) {} def main(): Int { val a = new Factor(7); val f = [=](x: Factor) -> { return x.n; }; return f(<-a); }
""", 7
    yield "struct_param", """
struct Factor(n: Int) {} def main(): Int { val a = new Factor(7); val f = [=](x: Factor) -> { return x.n; }; return f(a); }
""", 7
    yield "wide_infer", """
def main(): Int { val f = [=](x: Double) -> { return x + 0.25; }; val r = f(2.5); if (r == 2.75) { return 7; } return 1; }
""", 7
    yield "wrong_type", """
def main(): Int { val f = [=](x: Double) -> { return x; }; val y: Double = f("z"); return 1; }
""", None
    yield "bad_result", """
def main(): Int { val f: (Int) => Int = [=](x: Int) -> { return "z"; }; return f(1); }
""", None
    yield "double_local", """
def main(): Int { val f = [=](x: Double) -> { val y = x + 0.25; return y; }; val r: Double = f(2.5); if (r == 2.75) { return 7; } return 1; }
""", 7
    yield "string_concat", """
def main(): Int { val f = [=](x: String) -> { return x + "!"; }; val s = f("abc"); return s.length; }
""", 4
    yield "copy_closure", """
def main(): Int { val f = [=](x: Int) -> { return x + 1; }; val g = f; return g(6); }
""", 7
