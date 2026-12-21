# std.net

[Standard library](README.md) · [Source](../../lib/std/net.csec)

Plain TCP for text. Calls block the calling OS thread. Received text ends at the first NUL. For HTTPS use [std.http](std.http.md). This example expects a local echo server on port 9000.

```tessera
import std.net

def main(): Int {
    val socket = tcpConnect("127.0.0.1", 9000);
    if (socket < 0) { return 1; }
    if (tcpSend(socket, "ping") > 0) {
        println(tcpReceive(socket, 64));
    }
    tcpClose(socket);
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `tcpConnect(host: String, port: Int): Long` | Connect to a host and port. Returns a socket or `-1`. |
| `tcpListen(host: String, port: Int, backlog: Int): Long` | Bind a listening socket with the specified pending connection backlog. Returns `-1` on failure. |
| `tcpAccept(server: Long): Long` | Wait for a connection. Returns a new client socket or `-1`. The listener stays open. |
| `tcpSend(socket: Long, data: String): Int` | Send text and return the byte count or `-1`. |
| `tcpReceive(socket: Long, maxBytes: Int): String` | Read up to the byte limit. An empty string can indicate a closed connection. A read can contain only part of a message. |
| `tcpClose(socket: Long): Int` | Close a client socket or listener. Returns zero on success or `-1` on failure. |
