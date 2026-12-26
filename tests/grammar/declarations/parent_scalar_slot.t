class Pair(a: Int, b: Int) {
    var count: Int = 3;
    def total(): Int = a + b + count
}
class Single(value: Int) extends Pair {
    def update(): Unit { super.count += 1; }
}
def main(): Int {
    val item = new Single(9);
    item.update();
    if (item.total() != 13) { return 1; }
    return item.value - 9;
}
