precedencegroup Link {
    higherThan: Addition, Shift;
    lowerThan: Multiplication;
    associativity: none;
}
infix operator <+> : Link;
infix operator ⨁ : Link;
struct D(v: Int);
def operator <+>(a: D, b: D): Int = a.v + b.v
def operator ⨁(a: D, b: D): Int = a.v - b.v
def main(): Int {
    val d = new D(9);
    if ((d ⨁ d) != 0) { return 1; }
    return (d <+> d) - 18;
}
