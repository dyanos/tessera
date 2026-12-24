import std.json;
import std.binary;
import macro std.serde;

[@Derive(Serialize, Deserialize)]
struct Point(x: Float, y: Long) {}

[@Derive(Serialize, Deserialize)]
struct Batch(origin: Point, ids: Array<Int>, label: Option<String>, scores: Dict<String, Int>) {
    var level: Int = 0;
}

def forward(text: String): Result<Batch, String> {
    val value = BatchFromJson(text)?;
    return Ok(value);
}

def main(args: Array<String>): Int {
    val label: Option<String> = Some("ok");
    val scores = {"x.y": 7, "z": 8};
    var batch = new Batch(new Point(1.25, 9007199254740993), [5, -6], label, <- scores);
    batch.level = 42;
    val text = batch.toJson();
    if (text.isErr()) { return 1; }
    val decoded = forward(text.unwrap());
    if (decoded.isErr()) { return 2; }
    val b = decoded.unwrap();
    if (b.origin.x != 1.25 || b.origin.y != 9007199254740993 || b.level != 42) { return 3; }
    if (b.ids[1] != -6 || b.label.unwrap() != "ok" || b.scores["x.y"] != 7) { return 4; }
    if (!forward("{}").isErr()) { return 8; }
    val empty = BatchFromJson("{\"origin\":{\"x\":1,\"y\":0},\"ids\":[],\"label\":null,\"scores\":{},\"level\":0}");
    if (empty.isErr()) { return 9; }
    val e = empty.unwrap();
    if (!e.label.isNone()) { return 10; }
    if (args.length > 0) {
        if (!batch.saveBinary(args[0])) { return 5; }
        val loaded = BatchLoadBinary(args[0]);
        if (loaded.isErr()) { return 6; }
        val r = loaded.unwrap();
        if (r.ids[0] != 5 || r.label.unwrap() != "ok" || r.scores["z"] != 8 || r.level != 42) { return 7; }
        val writer = binaryWriter(args[0]);
        writer.writeFloat(1.0);
        writer.writeLong(1);
        writer.writeCount(0);
        writer.writeByte(2);
        if (!writer.close() || !BatchLoadBinary(args[0]).isErr()) { return 11; }
        val raw = rawBinaryWriter(args[0]);
        if (!PointWriteBinary(&raw, &batch.origin) || !raw.close() || fileSize(args[0]) != 12) { return 12; }
        val reader = rawBinaryReader(args[0]);
        val point = PointReadBinary(&reader);
        if (!reader.close() || point.isErr() || point.unwrap().y != 9007199254740993) { return 13; }
    }
    return 0;
}
