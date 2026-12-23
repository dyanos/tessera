constexpr def risk(x: Int): Int { return 1 / x; }
def main(): Int {
    if (constexpr(false && risk(0) == 1)) { println("true"); } else { println("false"); }
    return 0;
}
