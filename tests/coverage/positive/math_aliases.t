def main(): Int {
    if (System.Math.Ceiling(0.5) != 1.0) { return 1; }
    if (System.Math.Log10(100.0) != 2.0) { return 2; }
    if (System.Math.Asin(0.0) != 0.0) { return 3; }
    if (System.Math.Acos(1.0) != 0.0) { return 4; }
    if (System.Math.Atan(0.0) != 0.0) { return 5; }
    return 0;
}
