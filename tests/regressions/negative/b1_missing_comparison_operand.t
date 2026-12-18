// expect-error: Expected expression after '<'
// expect-line: 4
def main(): Int {
    if (1 <) { return 1; }
    return 0;
}
