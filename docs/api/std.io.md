# std.io

[Standard library](README.md) · [Source](../../lib/std/io.csec)

Read binary files in chunks or map the entire file read-only. Byte offsets start at zero. The example reads the first chunk of a local file named `data.txt`.

```tessera
import std.io

def main(): Int {
    val file = openRead("data.txt");
    if (file == 0) { return 1; }
    val chunk = readChunk(file, 4096);
    val count = lastReadCount(file);
    if (count > 0) { println(chunk[0]); }
    releaseChunk(chunk);
    closeFile(file);
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `fileSize(path: String): Long` | File size in bytes, or `-1` on failure. |
| `openRead(path: String): Long` | Open for binary reading. A zero handle means failure. |
| `seekTo(file: Long, offset: Long): Boolean` | Seek to an absolute byte offset. Returns true on success. |
| `readChunk(file: Long, maxBytes: Int): String` | Allocate a chunk of up to `maxBytes` bytes. Use the separate count even for data containing NUL. |
| `lastReadCount(file: Long): Long` | Number of bytes in the latest read. Stop reading at zero. |
| `closeFile(file: Long): Int` | Close an open file and return zero. |
| `releaseChunk(chunk: String): Int` | Release one chunk and return zero. Never pass a literal or mapped view. |
| `parseLong(text: String, fallback: Long): Long` | Parse decimal text or return the fallback. |
| `parseInt(text: String, fallback: Int): Int` | Parse as a Long with the supplied fallback, then narrow to Int. |
| `mapFile(path: String): Long` | Map a file read-only. A zero handle means failure. |
| `mappedBytes(mapping: Long): String` | Borrow the bytes until unmapping. Index only within the mapped size. No terminating NUL is guaranteed. |
| `mappedSize(mapping: Long): Long` | Length of the mapping in bytes. |
| `unmapFile(mapping: Long): Int` | Invalidate all views and release the mapping. Returns zero. |

## Writing bytes

Use `openFile(path, "wb")` to create or truncate a binary file and `"ab"` to append.
`File.writeBytes(bytes: &Array<Int>): Long` writes one byte per element, including zero.
It validates the entire array before writing and returns `-1` for values outside 0 through 255 or a closed or read-only handle. Check the byte count and flush result for I/O errors.

```tessera
import std.io

def main(): Int {
    val bytes: Array<Int> = [65, 0, 255];
    val file = openFile("bytes.bin", "wb");
    val count = file.writeBytes(&bytes);
    val flushed = file.flush();
    file.close();
    if (count != bytes.length or !flushed) { return 1; }
    return 0;
}
```

For typed values and length-prefixed strings, see [std.binary](std.binary.md).
