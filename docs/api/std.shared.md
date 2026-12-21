# std.shared

[Standard library](README.md) · [Source](../../lib/std/shared.csec)

Use zero-based `index` for eight-byte slots and `offset` for individual bytes or
strings. Both address the same storage. Slot 2 begins at byte 16.
Out-of-range numeric reads yield zero and writes are ignored.
Protect compound operations and concurrent non-atomic access with the region lock.
The `csec_shm_*` declarations are runtime bindings.

```tessera
import std.shared

def main(): Int {
    val region = sharedNew(32);
    sharedSetLong(region, 0, 40);
    println(sharedAddLong(region, 0, 2));
    sharedWriteString(region, 8, "done");
    println(sharedReadString(region, 8));
    return sharedClose(region);
}
```

## Regions and locks

| Signature | Behavior |
| --- | --- |
| `sharedNew(bytes: Long): Long` | Allocates a region private to this program for use by threads and microthreads. |
| `sharedOpen(name: String, bytes: Long): Long` | Opens a named region across processes in the user session. The first opener creates zero-filled storage. Use the same size across processes. |
| `sharedSize(shared: Long): Long` | Returns the region capacity in bytes. |
| `sharedLock(shared: Long): Int` | Acquires the region-wide lock across participating processes. Returns 0. |
| `sharedUnlock(shared: Long): Int` | Releases the lock and returns 0. |
| `sharedClose(shared: Long): Int` | Releases this handle and returns 0. |
| `sharedRemove(name: String): Int` | On POSIX unlinks both the named region and the mailbox of the same name. Has no effect on Windows. Returns 0. |

## Eight-byte slots

| Signature | Behavior |
| --- | --- |
| `sharedGetLong(shared: Long, index: Long): Long` | Atomically loads an integer. |
| `sharedSetLong(shared: Long, index: Long, value: Long): Int` | Atomically stores an integer and returns 0. |
| `sharedAddLong(shared: Long, index: Long, delta: Long): Long` | Atomically adds the delta and returns the updated value. |
| `sharedCompareExchange(shared: Long, index: Long, expected: Long, desired: Long): Boolean` | Atomically stores the desired value if the current value equals the expected one. Returns whether the store succeeded. |
| `sharedGetDouble(shared: Long, index: Long): Double` | Reads a floating-point value. |
| `sharedSetDouble(shared: Long, index: Long, value: Double): Int` | Writes a floating-point value and returns 0. |

## Byte offsets

| Signature | Behavior |
| --- | --- |
| `sharedGetByte(shared: Long, offset: Long): Int` | Reads a byte as an integer. |
| `sharedSetByte(shared: Long, offset: Long, value: Int): Int` | Stores a byte and returns 0. |
| `sharedWriteString(shared: Long, offset: Long, text: String): Int` | Copies text including a trailing NUL. Returns the byte count excluding the terminator, or 0 if the full string does not fit. |
| `sharedReadString(shared: Long, offset: Long): String` | Copies text up to the first NUL or region boundary. Returns an empty string for an invalid offset. |
