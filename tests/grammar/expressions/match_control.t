def pair(): (Int, Int) = (1, 2)

def main(): Int {
    var n = 0;
    for (i <- 0 to 1) {
        i match {
            case 0 => while (n < 2) { n += 1; }
            case _ => for (j <- 0 until 3) { n += 1; }
        }
        i match {
            case 0 => unsafe { n += 1; }
            case _ => unatomic { n += 2; }
        }
    }
    if (n != 8) { return 1; }
    val x: Option<Int> = Some(7);
    1 match { case _ => val Some(v) = x else { return 2; }; }
    1 match { case _ => a, b = pair(); }
    1 match { case _ => val k = 2; }
    return 0;
}
