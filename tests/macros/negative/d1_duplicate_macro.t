// expect-error: macro 'm' is already defined
macro m { () => { 1 }; }
macro m { () => { 2 }; }
def main(): Int = 0
