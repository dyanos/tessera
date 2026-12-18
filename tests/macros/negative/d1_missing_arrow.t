// expect-error: expected '=>' after a macro pattern
macro m { ($x:expr) { $x }; }
def main(): Int = 0
