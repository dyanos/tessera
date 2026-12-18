macro sum {
    () => { 0 };
    ($x:expr $(, $rest:expr)*) => { $x + sum!($($rest),*) };
}

macro count {
    ($($x:tt)*) => { 0 $(+ one!($x))* };
}

macro one {
    ($x:tt) => { 1 };
}

macro atLeastOne {
    ($($x:expr),+) => { 0 $(+ one!($x))+ };
}

macro maybe {
    ($a:expr $(, $b:expr)?) => { $a $(- $b)? };
}

macro pairs {
    ($($k:ident = $v:expr);*) => { $(val $k = $v;)* };
}

macro nested {
    ($([$($x:expr),*]),*) => { 0 $($(+ $x)*)* };
}

macro choose {
    (zero) => { 0 };
    (one) => { 1 };
    ($other:ident) => { 99 };
}

def main(): Int {
    if (sum!() != 0) { return 1; }
    if (sum!(1, 2, 3, 4) != 10) { return 2; }
    if (count!(a b c d e) != 5) { return 3; }
    if (atLeastOne!(4, 5, 6) != 3) { return 4; }
    if (maybe!(10) != 10) { return 5; }
    if (maybe!(10, 3) != 7) { return 6; }
    pairs!(a = 1; b = 2; c = 3);
    if (a + b + c != 6) { return 7; }
    if (nested!([1, 2], [], [3]) != 6) { return 8; }
    if (choose!(zero) != 0 or choose!(one) != 1 or choose!(two) != 99) { return 9; }
    return 0;
}
