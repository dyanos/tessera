def idle() {}
def run() = idle()
def main(args: Array[String]): Int {
    run();
    return args.length;
}
