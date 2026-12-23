constexpr def noisy(): Int { println(98); return 1; }
def main(): Int {
    println(constexpr(noisy()));
    return 0;
}
