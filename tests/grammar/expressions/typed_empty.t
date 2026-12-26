def empty(): Array[Int] { return []; }
def main(): Int {
    val names: Array[String] = [];
    val ids = empty();
    if (names.length != 0 or ids.length != 0) { return 1; }
    return 0;
}
