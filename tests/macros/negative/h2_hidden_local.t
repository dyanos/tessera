// expect-error: Type error
macro declare {
    () => { val secret = 1; };
}

def main(): Int {
    declare!();
    return secret;
}
