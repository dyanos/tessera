def direct(): Int = { return 42; }

def nested(): Int {
    return { return 42; };
}

def choose(n: Int): Int = if (n > 0) { return 40; } else { 2; }

def invert(n: Int): Int = if (n > 0) { 40; } else { return 2; }

def both(n: Int): Int = {
    if (n > 0) { return 40; } else { return 2; }
}

def label(n: Int): String = {
    n match {
        case 1 => { return "yes" + n; }
        case _ => { return "no" + n; }
    }
}

def fromChar(n: Int): Int = { if (n > 0) { return 'A'; } 2; }

def initializer(n: Int): Int {
    val value = if (n > 0) { return 40; } else { 1; };
    return value + 1;
}

def asNat(n: Int): Nat {
    if (n > 0) { return 40; }
    return 2;
}

def main(): Int {
    if (direct() != 42 or nested() != 42) { return 1; }
    if (choose(1) + choose(0) != 42) { return 2; }
    if (invert(1) + invert(0) != 42) { return 3; }
    if (both(1) + both(0) != 42) { return 4; }
    if (label(1) != "yes1" or label(0) != "no0") { return 5; }
    if (fromChar(1) != 65 or fromChar(0) != 2) { return 6; }
    if (initializer(1) + initializer(0) != 42) { return 7; }
    if (asNat(1) + asNat(0) != 42) { return 8; }
    return 0;
}
