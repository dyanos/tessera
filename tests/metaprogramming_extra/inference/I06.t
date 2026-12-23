typed macro pass(x) { yield x; }
enum Maybe<T> { Empty, Present(value: T) }
def main(): Int {
    val result: Maybe<Int> = pass!(Maybe.Empty);
    println(7);
    return 0;
}
