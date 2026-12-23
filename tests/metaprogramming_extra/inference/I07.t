typed macro pass(x) { yield x; }
enum Maybe<T> { Empty, Present(value: T) }
def main(): Int {
    val result: Array[Int] = pass!(pass!([]));
    println(7);
    return 0;
}
