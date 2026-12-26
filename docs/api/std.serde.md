# std.serde

[Macro source](../../lib/std/serde.csec) · [Collection example](../../tests/macros/positive/serde_collections.t)

Import both codecs and the derive macro. Serialize adds instance methods to structs and enums. Deserialize generates functions prefixed with the type name. [Reflect](../reflection.md) is optional.

```tessera
import std.json;
import std.binary;
import macro std.serde;
import macro std.reflect;

[@Derive(Reflect, Serialize, Deserialize)]
struct Player(id: Int, name: String) {}

def main(): Int {
    val p = new Player(7, "Ada");
    val text = p.toJson();
    if (text.isErr()) { return 1; }
    val parsed = PlayerFromJson(text.unwrap());
    if (parsed.isErr()) { return 2; }
    if (!p.saveBinary("player.bin")) { return 3; }
    val saved = PlayerLoadBinary("player.bin");
    if (saved.isErr()) { return 4; }
    println(saved.unwrap().name);
    println(PlayerFieldType(PlayerFieldIndex("name")));
    return 0;
}
```

| Derive | Generated functions |
| --- | --- |
| Serialize | `p.toJson(): Result<String, String>`, `p.saveBinary(path): Boolean` |
| Deserialize | `PlayerFromJson(text)`, `PlayerLoadBinary(path)` return `Result<Player, String>` |
| Serialize into an existing document or stream | `PlayerWriteJson(doc, path, &p)`, `PlayerWriteBinary(&writer, &p)` return Boolean |
| Deserialize from an existing document or stream | `PlayerReadJson(doc, path)`, `PlayerReadBinary(&reader)` return `Result<Player, String>` |

The equivalent functions `PlayerToJson(&p)` and `PlayerSaveBinary(path, &p)` remain available. A record with owned fields such as arrays moves out of a Result on extraction. Extract it once. When managing streams directly, check the close result. File saves truncate the target and may leave partial output on failure.

## Reading packed integer records

`RawDeserialize` generates a function that borrows an open binary file and returns `Result<T, String>`. It reads fields in declaration order without padding, a TESS header or an array length prefix.

```tessera
import std.io;
import macro std.serde;

[@Derive(RawDeserialize)]
struct MapHeader(width: ui32, height: ui32) {}

[@Derive(RawDeserialize)]
struct SuperchunkBody(chunk_id: Array<ui32>) {}

def readMap(filePath: String, chunkCount: Int): Int {
    val source = openFile(filePath, "rb");
    val header = MapHeaderDeserialize(&source, little = true);
    if (header.isErr()) { source.close(); return 1; }
    val body = SuperchunkBodyDeserialize(&source, count = chunkCount);
    source.close();
    if (body.isErr()) { return 2; }
    println(header.unwrap().width);
    val chunks = body.unwrap();
    if (chunkCount > 0) { println(chunks.chunk_id[0]); }
    return 0;
}
```

The header consumes 8 bytes. The body consumes `4 * chunkCount` bytes. Little-endian is the default. Pass `little = false` for big-endian. Use constructor fields for immutable values. The derive accepts fixed-width signed and unsigned integers from 8 to 1024 bits and at most one array of those integers.

Supply `count: Int` only for records with an array. A negative count, more than 1,048,576 elements or a record exceeding 64 MiB fails before reading. A short read returns `Err` and consumes the available bytes. The caller closes the file.

## Field rules for Serialize and Deserialize

- Use explicitly typed concrete structs without inheritance. Constructor fields precede body fields. Deserialize requires mutable body fields. All JSON fields are required, including those with defaults. Extra keys are ignored.
- Scalars include Int, Long, Float, Double, Boolean, String and Char. Char uses one byte and a JSON integer from 0 to 255.
- Derive both codecs on nested records. Use one layer of Array<T>, Option<T> or Dict<String, T> per field. Recursive schemas, generic declarations and arbitrary classes are unsupported.
- Arrays store a count then elements. Dictionaries store a count then UTF-8 keys and values in iteration order. Duplicate keys fail. Option uses JSON null or a value, and a binary Boolean followed by the value when present.
- [Enums](../../tests/macros/positive/serde_enum.t) use a JSON string or an object with tag and fields for named payloads. Binary uses a zero-based Int tag followed by payloads in declaration order. Use simple named payload types. Unknown tags fail.
- File helpers use [std.binary](std.binary.md) version 1. The header identifies the encoding only. Reordering fields or variants may change meaning silently. Store an application version separately when evolving a schema. Use raw streams for fixed-width records.
- FromJson uses [strict parsing](std.json.md#strict-input). ReadJson accepts an existing document and cannot recover duplicate keys discarded by a permissive parser.
