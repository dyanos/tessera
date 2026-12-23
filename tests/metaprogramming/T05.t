import macro "typed.t";
def nextValue(): Int { println(99); return 3; }
def main(): Int {
    val tmp = 40;
    val result = twice!(nextValue());
    println(result);
    println(tmp);
    return 0;
}
