def main(): Int {
    def inc(x: Int): Int { return x + 1; }
    unsafe def twice(x: Int): Int { return x * 2; }
    unsafe { if (twice(inc(3)) != 8) { return 1; } }
    return 0;
}
