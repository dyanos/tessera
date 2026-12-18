// expect-error: custom failure
// expect-line: 5
macro fail { () => { compile_error!("custom failure") }; }
def main(): Int {
    return fail!();
}
