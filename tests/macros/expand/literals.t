macro show {
    ($v:literal) => { stringify!($v) };
}

def main(): Int {
    val letter = 'x';
    val pattern = r"hi";
    val printed = show!('x');
    val raw = show!(r"hi");
    return 0;
}
