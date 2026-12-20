class Holder(size: Int) {
    var items: Array<Int> = new Int[size];
    def count(): Long = items.length
}

def sizeOf(values: &Array<Int>): Long = values.length

def sum(values: &Array<Int>): Int {
    var total = 0;
    for (v <- values) { total = total + v; }
    return total;
}

def make(n: Int): Array<Int> {
    val made = new Int[n];
    return made;
}

def literalFrom(n: Int): Array<Int> {
    val a = [n, n, n];
    return a;
}

def emptyInts(): Array[Int] {
    return [];
}

def main(): Int {
    val names: Array[String] = [];
    if (names.length != 0) { return 13; }
    val empty = emptyInts();
    if (sizeOf(&empty) != 0) { return 14; }
    if (sum(&empty) != 0) { return 15; }
    val literal = [1, 2, 3];
    if (literal.length != 3) { return 1; }
    if ([4, 5, 6, 7].length != 4) { return 2; }
    if (sizeOf(&literal) != 3) { return 3; }
    val n = 5;
    val heap = new Int[n];
    if (heap.length != 5) { return 4; }
    val made = make(9);
    if (sizeOf(&made) != 9) { return 5; }
    val words = ["a", "bb"];
    if (words.length != 2) { return 6; }
    val doubled = map (x <- literal) { x * 2; };
    if (doubled.length != 3) { return 7; }
    val source = [1, 5, 9, 2];
    val big = filter (x <- source) { x > 3; };
    if (big.length != 2) { return 8; }
    val h = new Holder(6);
    if (h.count() != 6) { return 9; }
    var total: Long = 0;
    var i: Long = 0;
    while (i < heap.length) { total = total + 1; i = i + 1; }
    if (total != 5) { return 10; }
    val escaped = literalFrom(4);
    if (escaped.length != 3) { return 11; }
    if (sum(&literal) != 6) { return 12; }
    return 0;
}
