def main(): Int {
    if ((2 ** 3 ** 2) != 64 or -2 ** 2 != 4) { return 1; }
    val a: Long = 14;
    val b: Long = 6;
    if ((a without b) != 8 or !(a properSuperset b)) { return 2; }
    if ((2 + 3 * 4 << 1) != 28) { return 3; }
    if ((8 | 3 xor 1 & 0) != 11) { return 4; }
    return 0;
}
