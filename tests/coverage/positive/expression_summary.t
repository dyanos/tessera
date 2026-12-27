def main(): Int {
    var n = 3;
    n **= 2;
    val power = 2 ** 3 ** 2;
    val mixed = 1 + 2 * -3;
    val v = $$2 + 3$$;
    val info = stringify!('x');
    val opt: Option<Int> = Some(7);
    val a = opt ?? opt ?? 42;
    if (power != 64 or mixed != -5 or n != 9) { return 1; }
    if (v != 5.0 or info != "'x'" or a != 7) { return 2; }
    return 0;
}
