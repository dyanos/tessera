import macro "typed.t";
def main(): Int {
    println(badType!(1));
    return 0;
}
