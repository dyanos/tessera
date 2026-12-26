class Base(n: Int) { val count: Int = 1; }
class Child(n: Int) extends Base { def inc(): Unit { super.count = 7; } }
def main(): Int = 0
