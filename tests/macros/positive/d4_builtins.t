macro named {
    ($prefix:ident, $suffix:ident) => {
        def ident_concat!($prefix, $suffix)(): Int = 5
    };
}

named!(get, Five);

def main(): Int {
    if (stringify!(a + b) != "a + b") { return 1; }
    if (concat!("x", 1, "y") != "x1y") { return 2; }
    if (line!() != 12) { return 3; }
    if (column!() < 1) { return 4; }
    if (getFive() != 5) { return 5; }
    return 0;
}
