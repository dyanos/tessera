def value(o: Option<Int>): Int = o match {
    case Some(v) => v;
    case _ => 7;
}

def main(): Int {
    val missing = None;
    if (value(missing) != 7) { return 1; }
    return 0;
}
