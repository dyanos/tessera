def main(): Int {
    val s = stringify!("a\"b" "x\\y" "a\tb" "x\ny" [1,2]);
    if (s.length == 0) { return 1; }
    return 0;
}
