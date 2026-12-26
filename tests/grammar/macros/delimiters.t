macro dollar {
    [$$] => (stringify!($$))
}
macro select {
    { $x:literal } => [ $x ];
    () => { 0 }
}

def main(): Int {
    if (file!() != "delimiters.t") { return 1; }
    if (dollar![$] != "$") { return 2; }
    if (!select!{true}) { return 3; }
    if (select!() != 0) { return 4; }
    return 0;
}
