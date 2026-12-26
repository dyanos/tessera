def sign(n: Int): Int {
    return n match {
        case -2 | -1 if n < 0 => 1;
        case 0 => 2;
        case _ => 3;
    };
}
def main(): Int {
    if (sign(-2) != 1 or sign(-1) != 1 or sign(0) != 2 or sign(4) != 3) { return 1; }
    return 0;
}
