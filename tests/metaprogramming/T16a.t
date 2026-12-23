import macro "typed.t";
def nextValue(): Int { println(99); return 3; }
macro wrapper { ($x:expr) => { twice!($x) }; }
def main(): Int {
    println(wrapper!(nextValue()));
    return 0;
}
