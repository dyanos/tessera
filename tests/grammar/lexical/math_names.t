infix operator ⊕: Addition;
infix operator ⨁: Addition;
struct Count(n: Int) {}
def operator ⊕(lhs: Count, rhs: Count): Count = new Count(lhs.n + rhs.n)
def operator ⨁(lhs: Count, rhs: Count): Count = new Count(lhs.n * rhs.n)
def main(): Int {
    val 첫 = new Count(4);
    val 둘 = new Count(6);
    if ((첫⊕둘).n != 10 or (첫⨁둘).n != 24) { return 1; }
    return 0;
}
