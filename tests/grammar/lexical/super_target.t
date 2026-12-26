class Base(n: Int) {
    var count: Int = 1;
    def get(): Int = count
}

class Child(n: Int) extends Base {
    def set(x: Int): Unit { super.count = x; }
    def getCount(): Int = super.get()
}

def main(): Int {
    val b = new Child(2);
    b.set(7);
    return b.getCount() - 7;
}
