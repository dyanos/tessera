import macro "typed.t";
constexpr def factorial(n: Int): Int {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}

def nextValue(): Int { println(99); return 3; }
def main(): Int {
    println(known!(constexpr(factorial(5)))); println(known!(nextValue()));
    return 0;
}
