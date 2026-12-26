constexpr def square(n: Int): Int = n * n
def main(): Int {
    constexpr val side = 3;
    constexpr val area = constexpr(square(side));
    constexpr if (area == 9) { return 0; } else { return 1; }
}
