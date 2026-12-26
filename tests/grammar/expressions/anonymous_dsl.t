def main(): Int {
    val md = molecule {
        atom at (0.0, 0.0, 0.0);
        atom X;
        bond 0 1;
        lattice 2 x 2 spacing 1.0;
        steps 1;
    };
    val fluid = cfd { grid 4, 5; steps 1; };
    if (fluid != fluid or md != md) { return 1; }
    return 0;
}
