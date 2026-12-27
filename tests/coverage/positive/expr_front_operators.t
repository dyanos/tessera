def main(): Int {
    var bits = 23;
    bits &= 15;
    bits |= 8;
    bits ^= 3;
    if (bits != 12) { return 1; }
    val x: Float = -1.25f;
    return x match {
        case -1.25f => 0;
        case _ => 2;
    };
}
