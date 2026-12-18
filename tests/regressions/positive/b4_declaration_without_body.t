struct Point(x: Int, y: Int)

class Box(value: Int)

struct Marker(id: Int);

struct Tagged(tag: Int) {
    def twice(): Int = tag * 2
}

def main(): Int {
    val p = new Point(1, 2);
    val b = new Box(4);
    if (p.x + p.y != 3) { return 1; }
    if (b.value != 4) { return 2; }
    val m = new Marker(5);
    if (m.id != 5) { return 3; }
    if (new Tagged(3).twice() != 6) { return 4; }
    return 0;
}
