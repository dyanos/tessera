import std.json;
import std.binary;
import macro std.serde;

[@Derive(Serialize, Deserialize)]
struct Sample(x: Float) {}

def main(): Int {
    val parsed = SampleFromJson("{\"x\":1.000000059604644775390625000001}");
    if (parsed.isErr()) { return 1; }
    val value = parsed.unwrap();
    if (value.x != 1.00000011920928955078125f) { return 2; }
    val serialized = value.toJson();
    if (serialized.isErr() || serialized.unwrap() != "{\"x\":1.0000001}") { return 3; }
    if (0.1 + 0.2 <= 0.3) { return 4; }
    if ("${123.1:.20f}" != "123.09999999999999431566") { return 5; }
    return 0;
}
