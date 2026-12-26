template<Int N> def number(): Int = N
template<Long N> def wide(): Long = N
def main(): Int {
    if (number<0xA>() != 10 or number<0B101>() != 5 or number<0o11>() != 9) { return 1; }
    if (number<052>() != 42 or number<08>() != 8) { return 2; }
    if (08 != 8 or 009 != 9 or constexpr(08 + 052) != 50) { return 3; }
    if (wide<0x100000000>() != 4294967296 or 0x100000000 != 4294967296) { return 4; }
    return 0;
}
