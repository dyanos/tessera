constexpr def loopSame(x: Int): Int { return loopSame(x); }
def main(): Int {
    println(constexpr(loopSame(1)));
    return 0;
}
