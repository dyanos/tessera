// expect-error: unknown derive macro 'Nope'
import macro "../modules/procs.t";

[@Derive(Describe, Nope)]
struct Point(x: Int, y: Int) {}

def main(): Int = 0
