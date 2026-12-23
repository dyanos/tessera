constexpr def deeper(x: Int): Int { return deeper(x + 1); }
def main(): Int {
    println(constexpr(deeper(1)));
    return 0;
}
