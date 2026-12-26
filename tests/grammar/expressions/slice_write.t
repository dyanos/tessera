def main(): Int {
    val v = new Tensor<Double, 6>(0.0);
    v[::2] = 4.0;
    v[1:6:2] = 7.0;
    if (v[0] != 4.0 or v[5] != 7.0 or v[4] != 4.0) { return 1; }
    v[:3] = 2.0;
    v[3:] = 3.0;
    if (v[0] != 2.0 or v[2] != 2.0 or v[3] != 3.0 or v[5] != 3.0) { return 2; }
    return 0;
}
