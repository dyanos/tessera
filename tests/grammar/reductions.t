def main(): Int {
    val xs = [1, 2, 3];
    preduce(cpu, acc, x <- xs, 0) { acc + x; }
    val r = reduce(x <- xs, 0) { x + 1; };
    if (r != 4) { return 1; }
    return 0;
}
