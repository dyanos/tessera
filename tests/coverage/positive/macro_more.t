import macro "../../macros/modules/more_procs.t";

[@Derive(Element)]
struct Sequence(values: Array[Int]) {}

macro optionalTail {
    ($($x:literal),* ; $($name:ident)?) => { 0 $(+ $x)* };
}

macro choose {
    ([$if:literal]) => { $if };
    ({$if:literal}) => { $if };
}

def main(): Int {
    if (firstElement() != "Int") { return 1; }
    if (inspectParts!(a.b[1,2], {x,y}) != "a.b [1, 2] / { x, y }") { return 2; }
    if (inspectParts!([% a,b %], f(x,y)) != "[% a, b %] / f (x, y)") { return 3; }
    if (optionalTail!(; ok) != 0 or optionalTail!(19,23;) != 42) { return 4; }
    if (choose![[42]] + choose!{{1}} != 43) { return 5; }
    if (stringify!('x') != "'x'") { return 6; }
    if (stringify!(r"hi") != "r\"hi\"") { return 7; }
    return 0;
}
