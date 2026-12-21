# std.process

[Standard library](README.md) · [Source](../../lib/std/process.csec)

Run commands through the platform shell (`cmd.exe /c` on Windows, `/bin/sh -c` on POSIX).
Shell quoting and expansion apply. Use fixed commands or trusted input.
For interactive input and output use [std.pipe](std.pipe.md).
The `csec_os_process_*` declarations are runtime bindings.

```tessera
import std.process

def main(): Int {
    print(commandOutput("echo hello"));
    return 0;
}
```

## Commands

| Signature | Behavior |
| --- | --- |
| `runCommand(command: String): Int` | Waits for completion and returns the exit code, or -1 on launch failure. |
| `commandOutput(command: String): String` | Waits and returns captured standard output, including line endings. |
| `startProcess(command: String): Long` | Starts a command asynchronously. Returns a handle, or 0 on failure. |
| `processRunning(handle: Long): Boolean` | Tests whether the started command is still running. |
| `killProcess(handle: Long): Boolean` | Requests termination and reports success. Call waitProcess to release the handle. |
| `waitProcess(handle: Long): Int` | Waits for completion, consumes the handle and returns the exit code or -1 on error. |

## Calling process

| Signature | Behavior |
| --- | --- |
| `currentProcessId(): Int` | Returns the OS process ID of this program. |
| `exitProcess(code: Int): Int` | Immediately exits the current program with the supplied status. This call does not return. |
