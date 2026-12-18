macro swap {
    ($a:ident, $b:ident) => { val t = $a; $a = $b; $b = t; };
}

def main(): Int {
    var x = 1;
    var t = 2;
    swap!(x, t);
    return x;
}
