interface A { def f(): Int; }
interface B { def g(): Int; }
enum State implements A, B {
    Idle;
    def f(): Int = 1;
    def g(): Int = 2;
}
def main(): Int {
    val a = State.Idle;
    if (a.f() != 1 or a.g() != 2) { return 1; }
    return 0;
}
