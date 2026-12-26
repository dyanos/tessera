template<Int N>
def matrix(): Int {
    val m = Tensor<Double,N,N>(1.0);
    if (m[1,1] != 1.0) { return 1; }
    return 0;
}
def main(): Int = matrix<2>()
