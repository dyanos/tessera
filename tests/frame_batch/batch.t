def work(label: String): Int {
    if (label == "ok") { return 0; }
    return 1;
}

def handleError(item: String): String = item

def main(args: Array[String]): Int {
    if (args.length % 2 != 0) {
        println("invalid batch");
        return 2;
    }
    var attempts = "";
    var success = "";
    var errors = "";
    var cursor = 0;
    var steps = 0;
    val count = args.length / 2;
    while (cursor < count) {
        if (steps >= count) {
            println("step limit");
            return 70;
        }
        steps = steps + 1;
        val item = args[cursor * 2];
        attempts = attempts + " " + item;
        val status = work(args[cursor * 2 + 1]);
        if (status == 0) {
            success = success + " " + item;
        } else {
            val name = handleError(item);
            errors = errors + " " + name;
        }
        cursor = cursor + 1;
    }
    println("attempts" + attempts);
    println("success" + success);
    println("errors" + errors);
    return 0;
}
