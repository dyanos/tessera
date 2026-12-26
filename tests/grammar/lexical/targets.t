struct Point(var x: Int) {}

class Holder(var p: Point, var n: Int) {
    def set(n: Int): Unit {
        this.n = n;
    }
}

def main(): Int {
    val b = new Holder(new Point(3), 4);
    b.p.x += 4;
    b.set(9);
    if (b.p.x != 7 or b.n != 9) { return 1; }
    return 0;
}
