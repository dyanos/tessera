import macro "../modules/mymacros.t";

[@Derive(Named)]
struct Point(x: Int, y: Int) {}

def main(): Int {
    if (count!(a, b, c) != 3) { return 1; }
    if (PointName() != "Point") { return 2; }
    return 0;
}
