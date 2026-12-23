constexpr def risk(x: Int): Int { return 1 / x; }

def main(): Int {
    println(constexpr(risk(0)));
    return 0;
}
