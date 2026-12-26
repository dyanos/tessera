def square(x: Double): Double = x * x

def main(): Int {
    val first = square'(2.0);
    val second = square''(2.0);
    if (first < 3.999 or first > 4.001) { return 1; }
    if (second < 1.99 or second > 2.01) { return 2; }
    return 0;
}
