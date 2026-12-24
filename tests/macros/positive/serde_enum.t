import std.json;
import std.binary;
import macro std.serde;

[@Derive(Serialize, Deserialize)]
enum Color { Red, Green, Blue }

[@Derive(Serialize, Deserialize)]
enum Shape { Empty, Rect(w: Int, h: Int), Label(text: String) }

def main(args: Array<String>): Int {
    val color = Color.Green;
    val text = color.toJson();
    if (text.isErr() || text.unwrap() != "\"Green\"") { return 1; }
    if (ColorFromJson(text.unwrap()).unwrap() != Color.Green) { return 2; }
    if (!ColorFromJson("\"Other\"").isErr() || !ColorFromJson("1").isErr()) { return 3; }
    val rectangle = Shape.Rect(4, 5);
    val rect = ShapeToJson(&rectangle);
    if (rect.isErr()) { return 4; }
    val shape = ShapeFromJson(rect.unwrap());
    if (shape.isErr() || shape.unwrap().toString() != "Rect(4, 5)") { return 5; }
    if (!ShapeFromJson("{\"tag\":\"Rect\",\"fields\":{\"w\":1}}").isErr()) { return 6; }
    if (args.length == 0) { return 0; }
    val label = Shape.Label("hello");
    if (!label.saveBinary(args[0])) { return 7; }
    val decoded = ShapeLoadBinary(args[0]);
    if (decoded.isErr() || decoded.unwrap().toString() != "Label(hello)") { return 8; }
    val writer = binaryWriter(args[0]);
    if (!writer.writeInt(101) || !writer.close()) { return 9; }
    if (!ColorLoadBinary(args[0]).isErr()) { return 10; }
    return 0;
}
