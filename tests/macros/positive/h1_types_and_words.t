macro typed {
    ($name:ident) => {
        val $name: Array<Int> = [1, 2, 3];
    };
}

macro realSum {
    ($target:ident, $a:expr, $b:expr) => {
        val x: Double = $a;
        val y: Real = $b;
        $target = x + y;
    };
}

macro longOf {
    ($name:ident) => { val $name: Long = 7; };
}

macro shape {
    ($name:ident) => {
        interface $name {
            def area(): Int;
        }
    };
}

shape!(Shape);

class Sq(s: Int) implements Shape { def area(): Int = s * s }

def areaOf(x: Shape): Int = x.area()

def main(): Int {
    typed!(xs);
    if (xs[1] != 2) { return 1; }
    var total: Double = 0.0;
    realSum!(total, 1.5, 2.5);
    if (total != 4.0) { return 2; }
    longOf!(big);
    if (big != 7) { return 3; }
    if (areaOf(new Sq(3)) != 9) { return 4; }
    return 0;
}
