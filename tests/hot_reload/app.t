import delta

external def csec_os_process_id(): Int;

def seed(count: Int): Int = count

def tick(count: Int): Int = advance(seed(count))

def main(): Int {
    val log = commandLineArg(1);
    val token = commandLineArg(2);
    val runtimeDirectory = commandLineArg(3);
    if (posixChdir(runtimeDirectory) != 0) { return 25; }
    var count: Int = seed(0);
    if (systemFileAppendAllText(log, "start=${token}:${csec_os_process_id()}\n") != 0) { return 21; }
    while (true) {
        val command = readLine();
        if (command != "tick") { return 23; }
        count = tick(count);
        if (systemFileAppendAllText(log, "count=${count}:${csec_os_process_id()}\n") != 0) { return 22; }
    }
    return 24;
}
