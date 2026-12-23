import macro "typed.t";
def main(): Int {
    println(typeTag!(twice!(3)));
    return 0;
}
