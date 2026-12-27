object Counter = {
    def read(): Int = 42
}
def main(): Int {
    if (Counter.read() != 42) { return 1; }
    return 0;
}
