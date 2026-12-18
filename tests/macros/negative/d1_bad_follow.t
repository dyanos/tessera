// expect-error: may not be followed by '+'
macro m { ($x:expr + $y:expr) => { $x }; }
def main(): Int = 0
