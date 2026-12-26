class Buffer(var value: Int) {
    def sum(value: Int): Int = value + this.value
}

def bump(b: & mut Buffer): Unit { b.value += 1; }
def read(b: &Buffer): Int = b.value
def take(b: Buffer): Int = b.value

def main(): Int {
    var b = new Buffer(4);
    bump(& mut b);
    if (read(&b) != 5 or b.sum(8) != 13) { return 1; }
    return take(<-b) - 5;
}
