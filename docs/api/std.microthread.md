# std.microthread

[Standard library](README.md) · [Source](../../lib/std/microthread.csec)

A microthread runs cooperatively on the spawning OS thread. Its process ID is
local to that scheduler. Integer and text messages use separate FIFO queues.
Use a named function or a zero-argument lambda literal with copied captures.
The self-hosted compiler requires a named function.

The first two sections describe compiler intrinsics. Text functions wrap the
`csec_process_*` runtime bindings. See also [OS threads](std.thread.md).

```tessera
import std.microthread

def main(): Int {
    val parent = self();
    spawn([=]() -> {
        send(parent, 42);
        return 0;
    });
    println(receive());
    return joinProcesses();
}
```

## Scheduling

| Signature | Behavior |
| --- | --- |
| `spawn(body: () => Int): Int` | Schedules a new process and returns its ID. Send results explicitly to the caller. |
| `self(): Int` | Returns the current process ID. The initial process has ID 1. |
| `yield(): Int` | Gives other runnable processes a turn and returns 0. |
| `isAlive(pid: Int): Boolean` | Tests whether a process is still live. |
| `monitor(pid: Int, message: Int): Int` | Arranges for the caller to receive the supplied integer when the target exits. Returns 1 if registered, or 0 with immediate notification if already gone. |
| `processCount(): Int` | Counts live processes on this scheduler, including the caller. |
| `joinProcesses(): Int` | Runs other processes until none can progress. Returns how many others remain alive. Returning from main ends the program. |

## Integer messages

| Signature | Behavior |
| --- | --- |
| `send(pid: Int, message: Int): Int` | Enqueues an integer. Returns 1 on delivery or 0 for a dead target. |
| `receive(): Int` | Waits for and removes the oldest integer. A deadlock with no pending timeout terminates the program with status 70. |
| `receiveTimeout(milliseconds: Int, fallback: Int): Int` | Receives the next integer or returns the fallback when the wait expires. |
| `mailboxSize(): Int` | Counts pending integer messages for the caller. |

## Text messages

| Signature | Behavior |
| --- | --- |
| `sendText(pid: Int, text: String): Int` | Copies text into the target queue. Returns 1 on delivery or 0 for a dead target. |
| `receiveText(): String` | Waits for and removes the oldest string. |
| `receiveTextTimeout(milliseconds: Int, fallback: String): String` | Receives text or returns the fallback when the wait expires. |
| `textMailboxSize(): Int` | Counts pending strings for the caller. |
