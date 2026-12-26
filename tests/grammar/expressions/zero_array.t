def empty(): Array[String] = new String[]
def main(): Int {
    val xs = new Int[];
    val words = empty();
    if (xs.length != 0 or words.length != 0) { return 1; }
    return 0;
}
