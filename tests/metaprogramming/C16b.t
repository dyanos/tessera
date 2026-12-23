constexpr def factorial(n: Int): Int {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}

def main(): Int {
    constexpr val n = factorial(5);
    println(n);
    println(constexpr(factorial(0)));
    return 0;
}
