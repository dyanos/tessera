import std.thread

def tick(count: Int): Int = count + 1

def main(): Int {
    val worker = threadStart([=]() -> { return tick(1); });
    return threadJoin(worker);
}
