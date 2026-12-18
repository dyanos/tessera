// expect-error: helper
macro hiddenFn {
    () => { def helper(): Int = 7 };
}

hiddenFn!();

def main(): Int = helper()
