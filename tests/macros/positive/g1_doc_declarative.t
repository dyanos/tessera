macro square {
    ($x:expr) => { $x * $x };
}

macro swap {
    ($a:ident, $b:ident) => { val t = $a; $a = $b; $b = t; };
}

macro sum {
    () => { 0 };
    ($x:expr $(, $rest:expr)*) => { $x + sum!($($rest),*) };
}

def run(): Int {
    var t = 1;
    var u = 2;
    swap!(t, u);
    return square!(t + 1) + sum!(1, 2, 3);
}

def main(): Int {
    if (run() != 15) { return 1; }
    return 0;
}
