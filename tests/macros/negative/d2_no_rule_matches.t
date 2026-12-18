// expect-error: no rule of macro 'pick!' matches
// expect-line: 8
macro pick {
    (a) => { 1 };
    (b $x:expr) => { 2 };
}
def main(): Int {
    return pick!(c);
}
