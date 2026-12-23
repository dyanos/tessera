import macro "typed.t";
def other(): Int { val x = 3.5; return typeTag!(x); }
def main(): Int {
    val x = 3; println(typeTag!(x)); println(other());
    return 0;
}
