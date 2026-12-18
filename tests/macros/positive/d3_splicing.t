macro square {
    ($x:expr) => { $x * $x };
}

macro swap {
    ($a:ident, $b:ident) => {
        val t = $a;
        $a = $b;
        $b = t;
    };
}

macro maxOf {
    ($x:expr) => { $x };
    ($x:expr, $($rest:expr),+) => {
        if ($x > maxOf!($($rest),+)) { $x } else { maxOf!($($rest),+) }
    };
}

macro getter {
    ($name:ident, $value:expr) => {
        def $name(): Int = $value
    };
}

macro arr {
    ($($x:expr),*) => { [$($x),*] };
}

macro dictOf {
    ($(($k:expr, $v:expr)),*) => { {$($k: $v),*} };
}

getter!(answer, 42);
getter![zero, 0];

def main(): Int {
    val a = 2;
    if (square!(a + 1) != 9) { return 1; }
    if (100 / square!(2 + 3) != 4) { return 2; }
    var x = 1;
    var y = 2;
    swap!(x, y);
    if (x != 2 or y != 1) { return 3; }
    swap!{x, y}
    if (x != 1 or y != 2) { return 4; }
    if (maxOf!(3, 9, 4) != 9) { return 5; }
    if (answer() != 42 or zero() != 0) { return 6; }
    val made = arr!(1, 2, 3);
    if (made[0] != 1 or made[2] != 3) { return 7; }
    if (square!(square!(2)) != 16) { return 8; }
    val d: Dict<String, Int> = dictOf!(("a", 1), ("b", 3));
    if (d["b"] != 3) { return 9; }
    return 0;
}
