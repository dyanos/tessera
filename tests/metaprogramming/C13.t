constexpr def tree(x: Int): Int { if (x == 0) { return 1; } return tree(x - 1) + tree(x - 1); }
def main(): Int {
    println(constexpr(tree(20)));
    return 0;
}
