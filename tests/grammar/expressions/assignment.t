def main(): Int {
    var a = 0;
    var b = 0;
    a = b = 5;
    if (a != 5 or b != 5) { return 1; }
    val values = [5, 3];
    values[0] *= 5;
    values[0] /= 2;
    values[0] %= 5;
    values[0] **= 3;
    if (values[0] != 8) { return 2; }
    return 0;
}
