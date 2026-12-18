// expect-error: expected at least one repetition
macro m { ($($x:expr),+) => { 0 $(+ $x)+ }; }
def main(): Int = m!()
