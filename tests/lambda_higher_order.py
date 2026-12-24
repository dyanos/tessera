def examples():
    for name, parameter, expression in (
        ("argument", "x: Int", "1.5"),
        ("result", "x: Double", "1"),
        ("arity", "x: Double, y: Double", "x + y"),
    ):
        yield f"higher_order_wrong_{name}", f"""
def apply(f: (Double) => Double, x: Double): Double {{ return f(x); }}
def main(): Int {{
    val f = [=]({parameter}) -> {{ return {expression}; }};
    if (apply(f, 2.5) == 2.5) {{ return 7; }}
    return 2;
}}
""", None
