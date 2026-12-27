prefix operator !;
prefix operator +;
prefix operator -;
prefix operator *;
struct Amount(value: Int) {}
def operator !(a: Amount): Boolean = a.value == 0
def operator +(a: Amount): Int = a.value + 1
def operator -(a: Amount): Int = 0 - a.value
def operator *(a: Amount): Int = a.value * 2
def main(): Int {
    val n = new Amount(7);
    if (!n or +n != 8 or -n != -7 or *n != 14) { return 1; }
    return 0;
}
