// expect-error: cannot infer type argument 'T' of Option.None
// expect-absent: matched value is 'unknown'
def main(): Int {
    val a = None match { case Some(_) => 1; case _ => 0; };
    return a;
}
