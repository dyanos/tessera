def value(o: Option<Int>): Int = o match {
    case Some(v) => v;
    case _ => 0;
}

def main(): Int {
    var o = None;
    if (value(o) != 0) { return 1; }
    o = Some(4);
    if (value(o) != 4) { return 2; }
    return 0;
}
