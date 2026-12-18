def find(xs: Array<Int>, target: Int): Option<Int> {
    var found = None;
    for (x <- xs) {
        if (x == target) { found = Some(x); }
    }
    return found;
}

def main(): Int {
    val r = find([1, 2, 3], 2);
    if (!r.isSome()) { return 1; }
    if (find([1, 2, 3], 9).isSome()) { return 2; }
    return 0;
}
