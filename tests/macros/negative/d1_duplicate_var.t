// expect-error: duplicate metavariable '$x'
macro m { ($x:expr, $x:expr) => { $x }; }
def main(): Int = 0
