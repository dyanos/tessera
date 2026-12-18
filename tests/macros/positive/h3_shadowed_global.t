val scale: Int = 3;

def helper(): Int = 10

macro scaled {
    ($e:expr) => { $e * scale };
}

macro callsHelper {
    () => { helper() };
}

def withLocal(): Int {
    val scale = 100;
    return scaled!(2) + scale;
}

def withParam(scale: Int): Int = scaled!(scale)

def localHelper(): Int {
    val helper = 5;
    return callsHelper!() + helper;
}

def main(): Int {
    if (withLocal() != 106) { return 1; }
    if (withParam(5) != 15) { return 2; }
    if (withParam(scale = 6) != 18) { return 3; }
    if (localHelper() != 15) { return 4; }
    return 0;
}
