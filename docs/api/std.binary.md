# std.binary

[Standard library](README.md) · [Source](../../lib/std/binary.csec) · [Tests](../../tests/stdlib/positive/47_binary.csec)

Read and write file streams one value at a time. Use the same field order and types on both sides. Check `close()` before accepting the decoded values or reporting success.

```tessera
import std.binary

def main(): Int {
    val writer = binaryWriter("player.bin");
    writer.writeInt(7);
    writer.writeString("Alice");
    if (!writer.close()) { return 1; }

    val reader = binaryReader("player.bin");
    val id = reader.readInt();
    val name = reader.readString();
    if (!reader.close()) { return 2; }
    if (id != 7 or name != "Alice") { return 3; }
    return 0;
}
```

## Opening a stream

| Function | File format |
| --- | --- |
| `binaryWriter(path: String): BinaryWriter` | Create or truncate a file, then write the five header bytes `54 45 53 53 01` (ASCII TESS and version 1). |
| `binaryReader(path: String): BinaryReader` | Require the same header before reading the payload. |
| `rawBinaryWriter(path: String): BinaryWriter` | Create or truncate a headerless file for fixed-width values. |
| `rawBinaryReader(path: String): BinaryReader` | Read fixed-width values starting at offset zero. |

The header identifies the stream format. Applications must agree on their schema, including how to handle changes. The format provides no checksum or authentication. A failed write can leave a partial file.

## Value methods

Every `write…(value)` returns `Boolean`. The corresponding `read…()` returns the value type shown below. All multibyte numbers use little-endian order. Raw streams use the same encoding with no padding or pointers, and reject `String` and `Count`.

| Writer | Reader | Value type | Encoding |
| --- | --- | --- | --- |
| `writeByte` | `readByte` | `Int` | One byte from 0 through 255. |
| `writeBoolean` | `readBoolean` | `Boolean` | One byte, 0 or 1. |
| `writeInt` | `readInt` | `Int` | Signed 32-bit integer. |
| `writeLong` | `readLong` | `Long` | Signed 64-bit integer. |
| `writeFloat` | `readFloat` | `Float` | IEEE 754 binary32. |
| `writeDouble` | `readDouble` | `Double` | IEEE 754 binary64. |
| `writeString` | `readString` | `String` | A 32-bit byte count followed by UTF-8. Invalid UTF-8 or embedded NUL in the payload fails decoding. |
| `writeCount` | `readCount` | `Int` | A nonnegative 32-bit collection size. Use this method before allocating a collection. |

Each stream permits at most 64 MiB including the header, 16 MiB per string and 1,048,576 elements in total across all `Count` values. Use [File.writeBytes](std.io.md#writing-bytes) for arbitrary bytes, including NUL.

## Errors and closing

Both stream types have these methods.

| Method | Behavior |
| --- | --- |
| `ok(): Boolean` | True while open and error-free. Opening a missing input, a bad header, an invalid value, a short read or an exceeded limit leaves the stream in a failed state. |
| `fail(): Boolean` | Mark a schema or validation failure and return false. |
| `close(): Boolean` | Release the handle. Return false on previous failures, unread trailing data, I/O errors or repeated close. |

After failure, writes return false and reads return zero, false or an empty string. These values can also be valid data. Always close the stream, including on error, and check the result.
