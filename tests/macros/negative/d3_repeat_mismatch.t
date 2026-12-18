// expect-error: repeat a different number of times
macro zip { ($($a:expr),* ; $($b:expr),*) => { 0 $(+ $a * $b)* }; }
def main(): Int = zip!(1, 2 ; 3)
