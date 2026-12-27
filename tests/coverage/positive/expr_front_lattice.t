def main(): Int {
    val grid = molecule { lattice 0x3 x 0b10; steps 0; temperature 0.0; };
    if (grid != mdSimulate(6, 7, 0, 0.001, 0.0)) { return 1; }
    val mixed = molecule { lattice 010 x 0o2; lattice 08 x 1; atom H; bond 0, 1; steps 0; };
    if (mixed != mdSimulate(25, 30, 0, 0.001, 300.0)) { return 2; }
    val limit = molecule { lattice 2147483647 x 1; bond 0, 1; steps 0; };
    if (limit != mdSimulate(2147483647, 2147483647, 0, 0.001, 300.0)) { return 3; }
    return 0;
}
