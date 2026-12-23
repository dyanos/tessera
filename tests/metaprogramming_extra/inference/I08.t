typed macro pass(x) { yield x; }
enum Maybe<T> { Empty, Present(value: T) }
def main(): Int {
    val result: Array[Int] = pass!([1, 2]);
    println(7);
    return 0;
}
