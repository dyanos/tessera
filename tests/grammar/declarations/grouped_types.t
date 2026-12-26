def run(f: ((Int) => (Int)), n: (Int)): (Int) = f(n)
def twice(n: (Int)): (Int) = n * 2
def main(): Int {
    val answer: (Int)? = Some(run(twice, 21));
    return (answer ?? 0) - 42;
}
