import macro "typed.t";
def main(): Int {
    val a = new Tensor<Double, 2, 3>(1.0);
    val b = new Tensor<Double, 2, 4>(1.0);
    compatible!(a, b);
    return 0;
}
