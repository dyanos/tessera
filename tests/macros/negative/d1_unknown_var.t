// expect-error: unknown metavariable '$y'
macro m { ($x:expr) => { $y }; }
def main(): Int = 0
