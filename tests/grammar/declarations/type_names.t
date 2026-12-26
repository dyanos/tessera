external def probe(a: Int, b: Long, c: Short, d: Byte, e: Integer, f: Natural,
    g: Double, h: Float, i: Real, j: Bool, k: Boolean, l: Char, m: String): Unit;
external def other(a: Nat, b: Tensor<Double,1>, c: Vector[Int], d: Matrix[Double],
    e: Array[Int], f: Shared<T>, g: Weak<T>, h: Dict<Int, Int>, i: Set<Int>,
    j: Option<Int>, k: Result<Int, String>, l: Future<Int>): Void;
external def fixed(a: i8, b: i16, c: i32, d: i64, e: i128, f: i256, g: i512, h: i1024,
    j: ui8, k: ui16, l: ui32, m: ui64, n: ui128, p: ui256, q: ui512, r: ui1024): bool;
def main(): Int = 0
