macro withHelper {
    ($name:ident, $k:expr) => {
        def helper(): Int = $k
        def $name(): Int = helper() * 2
    };
}

withHelper!(fourteen, 7);
withHelper!(six, 3);

def helper(): Int = 1

def main(): Int {
    if (fourteen() != 14) { return 1; }
    if (six() != 6) { return 2; }
    if (helper() != 1) { return 3; }
    return 0;
}
