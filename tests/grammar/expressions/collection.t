def main(): Int {
    val a = [0..5] >>| map(_ * 2) >>| filter(_ > 4);
    val b = filter(_ < 4) <<| [0..5];
    val c = map(_ + 1) <<| [1..3];
    if (a.length != 3 or a[0] != 6) { return 1; }
    if (b.length != 4 or b[3] != 3) { return 2; }
    if (c[2] != 4) { return 3; }
    return 0;
}
