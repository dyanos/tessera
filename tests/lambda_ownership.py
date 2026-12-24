def examples():
    yield "string_escape", """
def greet(name: String): (Int) => Int {
    val message = name + "!";
    return [=](n: Int) -> { val len: Int = message.length; return len + n; };
}
def main(): Int {
    val f = greet("Tessera");
    return f(3);
}
""", 11

    yield "capture_class", """
class Factor(multiplier: Int) {}
def main(): Int {
    val factor = new Factor(6);
    val f = [=](n: Int) -> { return factor.multiplier * n; };
    return f(7);
}
""", 42

    yield "capture_struct", """
struct Label(text: String, score: Int) {}
def main(): Int {
    val label = new Label("abcd", 9);
    val f = [=](n: Int) -> { val text = label.text; return text.length + label.score + n; };
    return f(2);
}
""", 15

    yield "nested_closure", """
def main(): Int {
    val offset = 4;
    val outer = [=](x: Int) -> {
        val inner = [=](y: Int) -> { return x * y + offset; };
        return inner(5);
    };
    return outer(3);
}
""", 19

    yield "capture_closure", """
def main(): Int {
    val delta = 7;
    val inc = [=](x: Int) -> { return x + delta; };
    val twice = [=](x: Int) -> { return inc(inc(x)); };
    return twice(3);
}
""", 17

    yield "returned_closure", """
def adder(n: Int): (Int) => Int {
    val f = [=](x: Int) -> { return n + x; };
    return f;
}
def main(): Int {
    val a = adder(5);
    val b = adder(8);
    return a(2) + b(3);
}
""", 18

    yield "reference_escape", """
def unsafeAdder(n: Int): (Int) => Int {
    var count = n;
    return [&](x: Int) -> { return count + x; };
}
def main(): Int { return unsafeAdder(1)(2); }
""", None

    for mode, expected in (("=", 10), ("&", None)):
        name = "transitive_value_escape" if expected else "transitive_reference_escape"
        yield name, f"""
def outer(n: Int): (Int) => Int {{
    val inc = [{mode}](x: Int) -> {{ return x + n; }};
    return [=](t: Int) -> {{ return inc(t); }};
}}
def main(): Int {{
    val first = outer(7);
    val second = outer(4);
    if (second(3) != 7) {{ return 1; }}
    return first(3);
}}
""", expected
