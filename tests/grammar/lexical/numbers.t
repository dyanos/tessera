def main(): Int {
    if (0X2a != 42 or 0B101010 != 42 or 0O52 != 42 or 052 != 42) { return 1; }
    if (3. != 3.0 or 1.f != 1.0f or 5.e3 != 5000.0) { return 2; }
    if (1E+3F != 1000.0f or 15.0e-1f != 1.5F or 25E-1 != 2.5) { return 3; }
    val xs = [1..3];
    if (xs.length != 3 or xs[2] != 3) { return 4; }
    return 0;
}
