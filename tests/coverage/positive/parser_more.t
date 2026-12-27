enum Point<T> { Origin, Named(x: T) }

def readAliases(): Unit {
    System.Console.print("a");
    System.Console.println("b");
    System.Console.read();
    System.Console.ReadKey();
    System.Environment.GetEnvironmentVariable("TESS_LIB_PATH");
}

def socketAliases(host: String, port: Int, fd: Long): Unit {
    System.Net.Tcp.Connect(host, port);
    System.Net.Tcp.connect(host, port);
    System.Net.Tcp.Listen(host, port, 1);
    System.Net.Tcp.listen(host, port, 1);
    System.Net.Tcp.Accept(fd);
    System.Net.Tcp.accept(fd);
    System.Net.Tcp.Send(fd, "");
    System.Net.Tcp.send(fd, "");
    System.Net.Tcp.Recv(fd, 1);
    System.Net.Tcp.recv(fd, 1);
}

def main(): Int {
    if (!System.Math.ApproxEq(0.1 + 0.2, 0.3, 0.000001)) { return 1; }
    val p = Point<Int>.Named(42);
    val x = p match {
        case Point.Named(n) => n;
        case _ => 0;
    };
    if (x != 42) { return 2; }
    val keys = {(1 + 1), (3 + 4)};
    if (!(2 in keys)) { return 3; }
    return 0;
}
