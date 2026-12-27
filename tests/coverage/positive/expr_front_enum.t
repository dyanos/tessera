enum Flag<T> { Mark, Tagged(x: T) }
def main(): Int {
    val v = Flag<Int>.Mark;
    return v match {
        case Flag.Mark => 0;
        case Flag.Tagged(x) => 1;
    };
}
