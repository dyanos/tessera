def main(): Int {
    if (1.F != 1.0f or 1.E+2 != 100.0 or 5.e-1 != 0.5) { return 1; }
    val n = -1.5f;
    val branch = n match { case -1.5f => 7; case _ => 2; };
    if (branch != 7) { return 2; }
    if (concat!(-17, ":", -2.5) != "-17:-2.5") { return 3; }
    return 0;
}
