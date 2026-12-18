// expect-error: expands to nothing in expression position
macro nothing { () => { }; }
def main(): Int = nothing!() + 1
