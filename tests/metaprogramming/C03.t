constexpr def factorial(n: Int): Int {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}

def run(x: Int): Int { return constexpr(factorial(x)); }
def main(args: Array[String]): Int {
    println(run(Int(args[0][0]) - 48));
    return 0;
}
