def main(): Int {
    if (2 ** 3 ** 2 != 64 || -2 ** 2 != 4) { return 1; }
    if (2 * 3 ** 2 != 36) { return 2; }
    if (stringify!(<: >: <% # @) != "<: >: <% # @") { return 3; }
    if (stringify!(**= <<= >>= >>| <<| -> => <- ??) != "**= <<= >>= >>| <<| -> => <- ??") { return 4; }
    if (stringify!(&& ||) != "and or") { return 5; }
    if (false && 1 | 2) { return 6; }
    if ((1 xor 3 & 1) != 0) { return 7; }
    return 0;
}
