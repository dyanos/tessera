# std.thread

[Standard library](README.md) · [Source](../../lib/std/thread.csec)

Run work on OS threads. Each thread has its own [microthread scheduler](std.microthread.md).
Use a named function or a zero-argument lambda literal with by-value captures for
`threadStart`. The self-hosted compiler requires a named function.

Handles are `Long` values. Copying a handle gives access to the same object.
Join workers before releasing their shared resources or returning from `main`.
The `csec_*` declarations are runtime bindings.

```tessera
import std.thread

def worker(): Int {
    return 42;
}

def main(): Int {
    val job = threadStart(worker);
    println(threadJoin(job));
    return 0;
}
```

## Workers

| Signature | Behavior |
| --- | --- |
| `threadStart(body: () => Int): Long` | Starts the body in parallel and returns a thread handle. |
| `threadJoin(handle: Long): Int` | Waits, consumes the handle and returns the body result. Returns -1 on failure, including self-join. |
| `threadFinished(handle: Long): Boolean` | True for finished or unknown handles. A finished worker still needs joining. |
| `threadId(): Long` | Returns a numeric hash of the calling thread ID. |
| `threadSleep(milliseconds: Int): Int` | Suspends the calling OS thread for a positive duration. Returns 0. |
| `threadYield(): Int` | Offers the current time slice to the OS scheduler. Returns 0. |
| `hardwareThreads(): Int` | Reports hardware concurrency, or 1 if unavailable. |

## Non-recursive mutexes

| Signature | Behavior |
| --- | --- |
| `mutexNew(): Long` | Creates an unlocked mutex. |
| `mutexLock(handle: Long): Boolean` | Waits for acquisition and returns whether it succeeded. Other runnable microthreads can proceed. |
| `mutexTryLock(handle: Long): Boolean` | Attempts acquisition without waiting. Returns false on contention. |
| `mutexUnlock(handle: Long): Boolean` | Releases the lock. Returns false if already unlocked. |
| `mutexFree(handle: Long): Int` | Releases the handle. Call after all users have finished. Returns 0. |

## Atomic integers

| Signature | Behavior |
| --- | --- |
| `atomicNew(initial: Long): Long` | Creates an atomic cell initialized to the given value. |
| `atomicGet(handle: Long): Long` | Reads the current value. |
| `atomicSet(handle: Long, value: Long): Int` | Stores the value and returns 0. |
| `atomicAdd(handle: Long, delta: Long): Long` | Adds the delta atomically and returns the updated value. |
| `atomicCompareExchange(handle: Long, expected: Long, desired: Long): Boolean` | Stores the desired value only if the cell equals the expected value. Returns whether it changed the cell as requested. |
| `atomicFree(handle: Long): Int` | Releases the cell and returns 0. |

## Unbounded FIFO channels

| Signature | Behavior |
| --- | --- |
| `channelNew(): Long` | Creates a queue for Long values shared by threads and microthreads. |
| `channelSend(handle: Long, value: Long): Boolean` | Appends a value. Returns false if closed. |
| `channelReceive(handle: Long, fallback: Long): Long` | Waits for the oldest value. Returns the fallback when closed and drained. |
| `channelReceiveTimeout(handle: Long, milliseconds: Int, fallback: Long): Long` | Also returns the fallback if the wait expires. Pick a value outside your message range. |
| `channelTryReceive(handle: Long, fallback: Long): Long` | Removes the oldest value immediately, or returns the fallback if empty. |
| `channelSize(handle: Long): Int` | Counts queued values at the time of the call. |
| `channelClosed(handle: Long): Boolean` | Reports whether sends have stopped. Queued values can remain. |
| `channelClose(handle: Long): Int` | Stops sends and allows readers to drain the queue. Returns 0. |
| `channelFree(handle: Long): Int` | Closes the channel and releases its handle. Returns 0. |
