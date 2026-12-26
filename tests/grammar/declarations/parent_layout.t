class Base(n: Int) {
    var count: Int = 1;
    val label: String = "bas" + "e";
    def add(delta: Int): Unit { count += delta; }
    def get(): Int = count + n
    def text(): String = label
}
class Child(n: Int, extra: String) extends Base {
    var offset: Int = 2;
    def set(value: Int): Unit { super.count = value; }
    def update(): Unit { super.add(offset); }
    def read(): Int = super.get()
    def own(): String = extra
}
class Leaf(n: Int, extra: String, var tail: Int) extends Child {
    def bump(): Unit { super.offset += 1; tail += 2; }
}
def main(): Int {
    val item = new Leaf(10, "chi" + "ld", 7);
    if (item.read() != 11) { return 1; }
    item.set(4);
    item.bump();
    item.update();
    if (item.read() != 17) { return 2; }
    if (item.count != 7) { return 3; }
    if (item.offset != 3) { return 4; }
    if (item.tail != 9) { return 5; }
    if (item.text() != "base") { return 6; }
    if (item.own() != "child") { return 7; }
    return 0;
}
