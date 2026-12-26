enum State { Idle, Busy(n: Int) }
def get(s: State): Int {
    val State.Busy(n) = s else { return -1; };
    return n;
}
def idle(s: State): Int {
    val State.Idle = s else { return 1; };
    return 0;
}
def main(): Int {
    if (get(State.Busy(9)) != 9 or get(State.Idle) != -1) { return 1; }
    if (idle(State.Idle) != 0 or idle(State.Busy(3)) != 1) { return 2; }
    return 0;
}
