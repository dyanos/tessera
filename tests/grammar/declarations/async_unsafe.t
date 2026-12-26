async unsafe def value(): Int = 15
def main(): Int {
    unsafe { return value() - 15; }
}
