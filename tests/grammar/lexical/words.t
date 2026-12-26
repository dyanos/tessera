macro isName {
    ($v:ident) => { 1 };
    ($v:tt) => { 0 };
}

macro names {
    ($($word:tt)*) => { 0 $(+ isName!($word))* };
}

def main(): Int {
    if (names!(case class def else extends false) + names!(for if import match new null) + names!(object) != 0) { return 1; }
    if (names!(operator override return struct super this) + names!(true val var while to until) + names!(and or xor) != 0) { return 2; }
    if (names!(map pmap reduce preduce filter external) + names!(inline constexpr template typename mut box) + names!(unsafe unatomic) != 0) { return 3; }
    if (names!(async await go build break continue) + names!(enum molecule cfd ode protein) != 0) { return 4; }
    if (names!(_ interface implements requires ensures decreases) + names!(invariant) != 7) { return 5; }
    if (names!(effects cost memory parallelizable cpu simd) + names!(openmp gpu) != 8) { return 6; }
    if (names!(is in notin subset superset properSubset) + names!(properSuperset union diff without symdiff intersect) != 12) { return 7; }
    if (names!(inner outer tensor div mod implies) + names!(iff) != 7) { return 8; }
    if (names!(atom bond at steps dt temperature) + names!(grid viscosity velocity euler from step) + names!(lattice spacing chain mcmc) != 16) { return 9; }
    return 0;
}
