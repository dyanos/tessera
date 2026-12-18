macro declare {
    ($name:ident, $t:ty, $v:expr) => { val $name: $t = $v; };
}

macro isSome {
    ($value:expr, $p:pat) => {
        $value match {
            case $p => 1;
            case _ => 0;
        }
    };
}

macro run {
    ($b:block) => { if (true) $b };
}

macro stmts {
    ($($s:stmt);*) => { $($s;)* };
}

macro items {
    ($($i:item)*) => { $($i)* };
}

macro lit {
    ($l:literal) => { $l };
}

macro first {
    ($a:tt $($rest:tt)*) => { $a };
}

items! {
    def seven(): Int = 7
    def eight(): Int = 8
}

def main(): Int {
    declare!(n, Int, 40 + 2);
    if (n != 42) { return 1; }
    declare!(xs, Array<Int>, [1, 2, 3]);
    if (xs[2] != 3) { return 2; }
    val some: Option<Int> = Some(3);
    val none: Option<Int> = None;
    if (isSome!(some, Some(_)) != 1) { return 3; }
    if (isSome!(none, Some(_)) != 0) { return 4; }
    var hits = 0;
    run!({ hits = hits + 5; });
    if (hits != 5) { return 5; }
    stmts!(hits = hits + 1; hits = hits * 2);
    if (hits != 12) { return 6; }
    if (seven() + eight() != 15) { return 7; }
    if (lit!(-4) != -4) { return 8; }
    if (lit!("ab") != "ab") { return 9; }
    if (first!(9 (1 2) [3]) != 9) { return 10; }
    return 0;
}
