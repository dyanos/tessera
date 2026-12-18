def main(): Int {
    val macro = 3;
    if (twice!(macro) != 6) { return 1; }
    return 0;
}

macro twice {
    ($x:expr) => { $x * 2 };
}
