class Base(n: Int) {
    var count: Int = 1;
    def get(): Int = count
}
class Child(n: Int, extra: Int) extends Base {
    def set(count: Int): Unit { super.count = count; }
    def update(): Unit { super.count += 1; }
    def read(): Int = super.count
    def readViaThis(): Int = this.count
}
def main(): Int {
    val b = new Child(3, 15);
    b.set(6);
    b.update();
    if (b.read() != 7) { return 1; }
    if (b.readViaThis() != 7) { return 2; }
    return b.extra - 15;
}
