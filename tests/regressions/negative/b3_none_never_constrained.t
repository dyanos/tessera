// expect-error: cannot infer type argument 'T' of Option.None
// expect-absent: unknown
def main(): Int {
    val y = None;
    return 0;
}
