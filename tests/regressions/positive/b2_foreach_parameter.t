def total(xs: Array<Int>): Int {
    var s = 0;
    for (x <- xs) { s = s + x; }
    return s;
}

def main(): Int {
    if (total([1, 2]) != 3) { return 1; }
    return 0;
}
