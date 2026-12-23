constexpr def risk(x: Int): Int { return 1 / x; }
constexpr def selectValue(b: Boolean): Int { if (b) { return risk(0); } return 7; }
def main(): Int {
    println(constexpr(selectValue(false)));
    return 0;
}
