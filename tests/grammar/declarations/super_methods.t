class Base() {
    def value(): Int = 1
    def add(n: Int): Int = n + 3
    def add(n: String): Int = 42
}
class Child() extends Base {
    override def value(): Int = super.value() + 1
    override def add(n: String): Int = 10
    def sum(): Int = super.add(1)
    def original(): Int = super.add("x")
}
def main(): Int {
    val item = new Child();
    if (item.value() != 2) { return 1; }
    if (item.sum() != 4) { return 2; }
    if (item.add("x") != 10) { return 3; }
    if (item.original() != 42) { return 4; }
    return 0;
}
