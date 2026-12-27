constexpr var answer = 42;
async unsafe def identity(x: Int): Int = x
def apply(f: (Int, Int) => Int, g: () => Int): Int = f(g(), g())
def main(): Int {
    val f = [](x: Int, y: Int) -> { return x + y; };
    val g = []() -> { return 21; };
    return apply(f, g) - answer;
}
