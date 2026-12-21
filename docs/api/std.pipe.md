# std.pipe

[Standard library](README.md) · [Source](../../lib/std/pipe.csec)

Use an in-process pipe for threads and microthreads or a piped process for a
shell command. The two handle types both use `Long`. Pair `pipeNew` with
`pipeFree` and `pipeOpenProcess` with `processFinish`. Waiting readers allow
other runnable microthreads to proceed. The `csec_*` declarations bind the runtime.

```tessera
import std.pipe

def main(): Int {
    val p = pipeNew();
    pipeWriteLine(p, "ready");
    pipeClose(p);
    println(pipeReadLine(p));
    return pipeFree(p);
}
```

## In-process pipes

| Signature | Behavior |
| --- | --- |
| `pipeNew(): Long` | Creates a byte buffer with an open writing side. |
| `pipeWrite(pipe: Long, text: String): Int` | Appends text and returns the byte count, or 0 after closure. |
| `pipeWriteLine(pipe: Long, text: String): Int` | Appends text and a newline. The byte count includes the newline. |
| `pipeRead(pipe: Long, maxBytes: Int): String` | Waits for data or end of input. Reads up to the limit, or all buffered bytes for a nonpositive limit. |
| `pipeReadLine(pipe: Long): String` | Reads through a line ending and strips it. An empty string can mean a blank line or end of input. |
| `pipeClose(pipe: Long): Int` | Closes the writing side. Buffered data remains readable. Returns 0. |
| `pipeAtEnd(pipe: Long): Boolean` | True once writing has stopped and the buffer is empty. |
| `pipeAvailable(pipe: Long): Int` | Returns the number of buffered bytes. |
| `pipeFree(pipe: Long): Int` | Releases the pipe handle and returns 0. |

## Child processes

| Signature | Behavior |
| --- | --- |
| `pipeOpenProcess(command: String): Long` | Starts a trusted shell command with connected stdin and stdout. Returns 0 on failure. |
| `processWrite(process: Long, text: String): Int` | Writes text to child stdin and returns the byte count. |
| `processWriteLine(process: Long, text: String): Int` | Adds a newline before writing and returns the byte count. |
| `processCloseInput(process: Long): Int` | Signals end of input. Call before reading all output if the child waits for EOF. Returns 0. |
| `processReadLine(process: Long): String` | Reads a line from child stdout without its terminator. |
| `processReadAll(process: Long): String` | Collects remaining stdout until the child closes it. |
| `processOutputEnded(process: Long): Boolean` | Reports whether stdout has reached its end. |
| `processFinish(process: Long): Int` | Closes input, waits for exit and releases the handle. Returns the exit code or -1 on failure. |
