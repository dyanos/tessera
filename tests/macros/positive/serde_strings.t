import std.binary;
import std.json;
import macro std.serde;

[@Derive(Serialize, Deserialize)]
struct Part(name: String) {}

[@Derive(Serialize, Deserialize)]
struct Package(part: Part, tags: Array<String>, qty: Option<Char>, data: Dict<String, String>) {}

def main(args: Array<String>): Int {
    val text = "{\"part\":{\"name\":\"test\"},\"tags\":[\"a\",\"b\"],\"qty\":3,\"data\":{\"a.b\":\"hello\"}}";
    val restored = PackageFromJson(text);
    if (restored.isErr()) { return 1; }
    val p = restored.unwrap();
    val out = PackageToJson(&p);
    if (out.isErr()) { return 2; }
    if (out.unwrap() != text) { return 6; }
    if (args.length == 0) { return 0; }
    if (!PackageSaveBinary(args[0], &p)) { return 3; }
    val next = PackageLoadBinary(args[0]);
    if (next.isErr()) { return 4; }
    val b = next.unwrap();
    if (b.part.name != "test" || b.tags[0] != "a" || b.data["a.b"] != "hello" || Int(b.qty.unwrap()) != 3) { return 5; }
    return 0;
}
