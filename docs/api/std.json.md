# std.json

## Strict input

`parseJsonStrict(text)` returns a Json document. Check `isValid()` and `jsonLastError()`. Strict input rejects duplicate keys, invalid UTF-8, unpaired surrogates and escaped NUL. Limits are 16 MiB, depth 64 and 1,048,576 values. Use text without embedded zero bytes because the String ABI stops at NUL.

`doc.matches(path, typeName)` validates Int, Long, Float, Double, String, Boolean, Array or Object before getter conversion. Integer fields require integer tokens in range. The Boolean-returning setters are putInt, putLong, putFloat, putDouble, putString and putBoolean. Floating-point setters reject non-finite values.

## Document API

[Standard library](README.md) · [Source](../../lib/std/json.csec)

Parse and build JSON documents. Paths use `""` for the root, `user.name` for fields, `items[0]` for the first element and `items[-1]` for the last. Setters create intermediate containers and support `items[]` to append. Chain setters on the same document.

```tessera
import std.json

def main(): Int {
    val doc = jsonObject().set("items[].name", "Ada");
    println(doc.getString("items[0].name"));
    val snapshot = doc.copy("items");
    doc.set("items[0].name", "Lin");
    println(snapshot.getString("[0].name"));
    snapshot.free();
    doc.free();
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `jsonFlag(value: Boolean): Int` | Convert a Boolean to 1 or 0 for the runtime. |
| `jsonHandleValid(handle: Long): Boolean` | Check whether a runtime document handle is nonzero. |
| `parseJson(text: String): Json` | Parse JSON text. On failure, inspect `isValid()` and `jsonLastError()`. |
| `jsonObject(): Json` | Create an empty object. |
| `jsonArray(): Json` | Create an empty array. |
| `jsonLastError(): String` | Read the most recent JSON error message. |
| `jsonQuote(text: String): String` | Escape text and wrap it in JSON double quotes. |
| `jsonKey(name: String): String` | Build a quoted path step for a literal key, including dots or brackets. |

## Json

| Signature | Behavior |
| --- | --- |
| `isValid(): Boolean` | Check for a valid handle. Missing subtrees and failed parses are invalid. |
| `handle(): Long` | Expose the runtime handle without transferring ownership. |
| `has(path: String): Boolean` | Test whether a path exists, including explicit null. |
| `kind(path: String): String` | Return `null`, `bool`, `number`, `string`, `array`, `object` or `missing`. |
| `kind(): String` | Return the root kind. |
| `getString(path: String): String` | Read text, render numbers and booleans as text, or serialize a container. Null and missing paths give an empty string. |
| `getString(): String` | Read the root using the same conversion. |
| `getLong(path: String): Long` | Read an integer, defaulting to zero. |
| `getLong(path: String, fallback: Long): Long` | Read an integer with an explicit fallback. |
| `getDouble(path: String): Double` | Read a floating-point value, defaulting to zero. |
| `getDouble(path: String, fallback: Double): Double` | Read a floating-point value with an explicit fallback. |
| `getBool(path: String): Boolean` | Read a Boolean, defaulting to false. |
| `getBool(path: String, fallback: Boolean): Boolean` | Read a Boolean with an explicit fallback. |
| `length(): Long` | Count root elements, members or string bytes. Other kinds give zero. |
| `length(path: String): Long` | Count elements, members or string bytes at the path. |
| `key(path: String, index: Long): String` | Read an object key by zero-based position, or an empty string if unavailable. |
| `key(index: Long): String` | Read a key from the root object. |
| `get(path: String): Json` | Open a handle to a shared subtree. Edits are visible through both handles. |
| `copy(path: String): Json` | Deep-copy the selected subtree. |
| `copy(): Json` | Deep-copy the entire document. |
| `set(path: String, value: String): Json` | Store a string, escaping it during serialization. |
| `set(path: String, value: Long): Json` | Store an integer. |
| `set(path: String, value: Double): Json` | Store a floating-point number. |
| `set(path: String, value: Boolean): Json` | Store a Boolean. |
| `set(path: String, value: Json): Json` | Store a deep copy of another JSON value. |
| `setNull(path: String): Json` | Set explicit JSON null. |
| `setObject(path: String): Json` | Replace the value with an empty object. |
| `setArray(path: String): Json` | Replace the value with an empty array. |
| `setJson(path: String, json: String): Json` | Parse the supplied JSON text and store its value. |
| `push(path: String, value: String): Json` | Append a string to the selected array. |
| `push(path: String, value: Long): Json` | Append an integer. |
| `push(path: String, value: Double): Json` | Append a floating-point number. |
| `push(path: String, value: Boolean): Json` | Append a Boolean. |
| `push(path: String, value: Json): Json` | Append a copy of another JSON value. |
| `pushJson(path: String, json: String): Json` | Parse JSON text and append the resulting value. |
| `remove(path: String): Boolean` | Remove the selected value and report success. |
| `toString(): String` | Serialize the document compactly. |
| `toString(path: String): String` | Serialize the selected subtree compactly. |
| `pretty(): String` | Serialize the document with two-space indentation. |
| `pretty(path: String): String` | Indent the selected subtree by two spaces per level. |
| `free(): Int` | Release the handle and return zero. Release each distinct handle once. |

## Handle lifetime

`get` opens a separate handle even though the data is shared. In contrast, assigning a wrapper to another variable or chaining `set` aliases the same handle. Use `copy` when edits must be isolated. See the [JSON regression examples](../../tests/stdlib/positive/25_json.csec).
