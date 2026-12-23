import macro "typed.t";
def main(): Int {
    val a = convertValue!(1); val b = convertValue!(1.5); println(a + 0.5 == 2.0); println(b + "!");
    return 0;
}
