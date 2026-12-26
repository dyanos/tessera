class Base() {}
class Child() extends Base { var own: Int = 5; def inc(): Unit { super.own = 2; } }
def main(): Int = 0
