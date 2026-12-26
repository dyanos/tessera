typed macro answer(): Int { yield 42; }
typed macro pick(x): Int {
    require type(x) == Int;
    when known(x) yield value(x) + 1;
    yield x;
}
def runtime(n: Int): Int = pick!(n)
def main(): Int {
    if (pick!(41) != answer!()) { return 1; }
    if (runtime(7) != 7) { return 2; }
    return 0;
}
