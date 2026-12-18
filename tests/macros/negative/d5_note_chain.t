// expect-error: in expansion of outer!
macro inner { () => { val = 1 }; }
macro outer { () => { inner!() }; }
def main(): Int = outer!()
