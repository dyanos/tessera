macro addTmp {
    ($target:ident, $e:expr) => { val tmp = $e; $target = $target + tmp; };
}

macro varBinder {
    ($target:ident) => { var n = 5; n = n + 1; $target = $target + n; };
}

macro forBinder {
    ($target:ident, $limit:expr) => { for (i <- 0 until $limit) { $target = $target + i; } };
}

macro lambdaBinder {
    ($target:ident, $e:expr) => { val f = (x: Int) -> x + $e; $target = f(1); };
}

macro matchBinder {
    ($target:ident, $opt:expr) => {
        $target = $opt match {
            case Some(v) => v + $target;
            case None => 0;
        };
    };
}

macro isBinder {
    ($target:ident, $opt:expr) => { if ($opt is Some(v)) { $target = v * $target; } };
}

macro letElseBinder {
    ($target:ident, $opt:expr) => { val Some(w) = $opt else { return 90; }; $target = w + $target; };
}

macro tupleBinder {
    ($target:ident) => { var p = 0; var q = 0; p, q = twoValues(); $target = p * 10 + q; };
}

macro defineFn {
    ($name:ident) => { def $name(x: Int): Int { val y = x * 2; return y; } };
}

macro classMacro {
    ($name:ident) => { class $name(v: Int) { def get(): Int = v + 1 } };
}

macro genericFn {
    ($name:ident) => { template <typename T> def $name(value: T): T = value };
}

def twoValues(): (Int, Int) {
    return 1, 2;
}

defineFn!(double);
classMacro!(Box);
genericFn!(same);

def main(): Int {
    var tmp = 1;
    var acc = 0;
    addTmp!(acc, tmp + 1);
    if (acc != 2 or tmp != 1) { return 1; }

    var n = 10;
    varBinder!(n);
    if (n != 16) { return 2; }

    val i = 100;
    var s = 0;
    forBinder!(s, 4);
    if (s != 6 or i != 100) { return 3; }

    val x = 1000;
    var r = 0;
    lambdaBinder!(r, x);
    if (r != 1001) { return 4; }

    val v = 3;
    var m = 10;
    val opt: Option<Int> = Some(v);
    matchBinder!(m, opt);
    if (m != 13 or v != 3) { return 5; }

    var k = 2;
    isBinder!(k, opt);
    if (k != 6) { return 6; }

    val w = 40;
    var z = 1;
    letElseBinder!(z, opt);
    if (z != 4 or w != 40) { return 7; }

    var p = 7;
    var q = 8;
    var t = 0;
    tupleBinder!(t);
    if (t != 12 or p != 7 or q != 8) { return 8; }

    val y = 5;
    if (double(21) != 42 or double(x = 4) != 8 or y != 5) { return 9; }
    if (new Box(4).get() != 5) { return 10; }
    if (same(9) != 9) { return 11; }
    return 0;
}
