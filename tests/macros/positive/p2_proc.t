import macro "../modules/procs.t";

[@twice(2)]
def base(): Int = 21

[@Derive(Describe)]
struct Point(x: Int, y: Int) {}

def main(): Int {
    if (sum!(1, 2, 3 * 4) != 15) { return 1; }
    var tmp = 10;
    var acc = 1;
    makeTemp!(acc, tmp + 5);
    if (acc != 16 or tmp != 10) { return 2; }
    defineCaller!(7);
    if (exported != 7) { return 3; }
    if (baseTwice() != 42) { return 4; }
    if (PointInfo() != "Point") { return 5; }
    if (new Point(1, 2).y != 2) { return 6; }
    return 0;
}
