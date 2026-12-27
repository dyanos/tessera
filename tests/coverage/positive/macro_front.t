import macro "../../macros/modules/procs.t";

macro literalValue {
    ($x:literal) => { 1 };
}

macro classify {
    ($p:pat if $x:literal) => { $x };
    ($t:ty = $x:literal) => { $x };
    ($t:ty | $x:literal) => { $x };
    ($t:ty : $x:literal) => { $x };
    ($t:ty > $x:literal) => { $x };
    ($t:ty { $x:literal }) => { $x };
    ($p:pat [ $x:literal ]) => { $x };
}

macro nested {
    ($x:literal) => { literalValue!($x) };
}

def pairSum(a: Int, b: Int): Int = a + b

def main(): Int {
    if (literalValue!(0x2a) + literalValue!(0o52) + literalValue!(0b10) != 3) { return 1; }
    if (literalValue!(1.5f) + literalValue!(1e2) + literalValue!('c') != 3) { return 2; }
    if (literalValue!(true) + literalValue!(false) + nested!(r"dogs") != 3) { return 3; }
    if (classify!(_ if 3) != 3 or classify!(Int = 4) != 4) { return 4; }
    if (classify!(Int | 5) != 5 or classify!(Int : 6) != 6) { return 5; }
    if (classify!(Int > 7) != 7 or classify!(Int { 8 }) != 8) { return 6; }
    if (classify!(_ [9]) != 9) { return 7; }
    if (sum!() != 0 or sum!(pairSum(10, 20), [1, 2, 3][1], (10)) != 42) { return 8; }
    if (concat!(-42, "!", -3) != "-42!-3") { return 9; }
    if (concat!() != "" or concat!("a", ",", true,) != "a,true") { return 10; }
    return 0;
}
