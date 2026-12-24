import std.json;
import std.binary;
import macro std.reflect;
import macro std.serde;

[@Derive(Reflect, Serialize, Deserialize)]
struct Player(id: Int, name: String, hp: Int, x: Double, active: Boolean) {}

def main(args: Array<String>): Int {
    val player = new Player(-3, "Ada", 100, 1.5e0, true);
    val text = player.toJson();
    if (text.isErr()) { return 1; }
    if (text.unwrap() != PlayerToJson(&player).unwrap()) { return 10; }
    val parsed = PlayerFromJson(text.unwrap());
    if (parsed.isErr()) { return 2; }
    val p = parsed.unwrap();
    if (p.id != -3 || p.name != "Ada" || p.hp != 100 || p.x != 1.5e0 || !p.active) { return 3; }
    if (!PlayerFromJson("{}").isErr()) { return 4; }
    if (!PlayerFromJson("{\"id\":1.1,\"name\":\"a\",\"hp\":1,\"x\":0,\"active\":true}").isErr()) { return 5; }
    if (PlayerFieldName(1) != "name") { return 6; }
    if (args.length > 0) {
        val path = args[0];
        if (!player.saveBinary(path) || fileSize(path) != 29) { return 7; }
        val restored = PlayerLoadBinary(path);
        if (restored.isErr() || restored.unwrap().name != "Ada") { return 8; }
        val writer = binaryWriter(path);
        writer.writeInt(1);
        writer.writeInt(999);
        if (!writer.close() || !PlayerLoadBinary(path).isErr()) { return 9; }
    }
    return 0;
}
