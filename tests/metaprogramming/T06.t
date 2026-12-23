import macro "typed.t";
def firstValue(): Int { println(11); return 2; }
def secondValue(): Int { println(22); return 3; }
def main(): Int {
    println(ordered!(firstValue(), secondValue()));
    return 0;
}
