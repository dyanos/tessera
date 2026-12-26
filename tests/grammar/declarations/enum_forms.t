enum Answer<typename T, U> { Good(value: T); Bad(err: U) Empty }

def main(): Int {
    val x: Answer<Int, String> = Good(13);
    return x match {
        case Good(v) => v - 13;
        case Bad(_) => 1;
        case Empty => 2;
    };
}
