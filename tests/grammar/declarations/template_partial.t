template<typename T> partial struct Wrapped(value: T) {}
template<typename T> partial struct Wrapped { def get(): T = value }
def main(): Int {
    val w = new Wrapped<Int>(7);
    return w.get() - 7;
}
