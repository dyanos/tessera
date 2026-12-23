import macro "typed.t";
def getInt(): Int { return 7; }
def main(): Int {
    requireInt!(getInt());
    return 0;
}
