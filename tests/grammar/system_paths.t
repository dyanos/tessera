def consoleInput(): Unit {
    System.Console.ReadLine();
    System.Console.ReadKey();
    System.Console.ReadInt();
    System.Console.ReadDouble();
}
def socketCalls(host: String, port: Int): Unit {
    val listener = System.Net.Tcp.Listen(host, port, 1);
    val client = System.Net.Tcp.Connect(host, port);
    val accepted = System.Net.Tcp.Accept(listener);
    System.Net.Tcp.Send(client, "ok");
    System.Net.Tcp.Recv(accepted, 2);
    System.Net.Tcp.Close(accepted);
    System.Net.Tcp.Close(client);
    System.Net.Tcp.Close(listener);
}
def main(): Int {
    if (System.Environment.CommandLineArgCount() != 1) { return 1; }
    if (System.Environment.CommandLineArg(0).length == 0) { return 2; }
    return 0;
}
