def otherwise(op: String): String { return op; }
def choose(op: String, kind: String): String {
    if (kind.startsWith("ui")) {
        return op match {
            case "/" => "udiv"
            case "%" => "urem"
            case _ => otherwise(op)
        };
    }
    return otherwise(op);
}
def main(): Int {
    val first: String = choose("/", "ui8");
    val second: String = choose("%", "ui16");
    val third: String = choose("?", "ui64");
    val fourth: String = choose("/", "i64");
    if (first == "udiv") {
        if (second == "urem") {
            if (third == "?") {
                if (fourth == "/") { return 0; }
            }
        }
    }
    return 1;
}
