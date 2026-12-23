constexpr def factorial(n: Int): Int {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}

def main(): Int {
    println(constexpr(factorial(3)));
    println(constexpr(factorial(5)));
    println(constexpr(factorial(3)));
    return 0;
}
