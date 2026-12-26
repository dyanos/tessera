import std.io;
import macro std.serde;

[@Derive(RawDeserialize)]
struct MapHeader(width: ui32, height: ui32) {}

[@Derive(RawDeserialize)]
struct Body(ids: Array<ui32>) {}

def main(args: Array<String>): Int {
    val path = args[0];
    val out = openFile(path, "wb");
    val bytes: Array<Int> = [0, 0, 0, 0, 4, 3, 2, 1, 255, 255, 255, 255, 1, 2, 3, 4, 7];
    if (out.writeBytes(&bytes) != 17) { return 1; }
    out.close();

    val source = openFile(path, "rb");
    val header = MapHeaderDeserialize(&source, little = true);
    if (header.isErr()) { return 2; }
    val decoded = header.unwrap();
    if (decoded.width != 0 || decoded.height != 16909060) { return 3; }
    if (!BodyDeserialize(&source, count = -1, little = false).isErr()) { return 4; }
    if (!BodyDeserialize(&source, count = 2147483647).isErr()) { return 9; }
    if (BodyDeserialize(&source, count = 0).isErr()) { return 10; }
    val result = BodyDeserialize(&source, count = 2, little = false);
    if (result.isErr()) { return 5; }
    val body = result.unwrap();
    val ids: &Array<ui32> = &body.ids;
    if (ids.length != 2 || body.ids[0] != 4294967295 || body.ids[1] != 16909060) { return 6; }
    if (!MapHeaderDeserialize(&source, little = true).isErr()) { return 7; }
    if (source.lastReadCount() != 1) { return 8; }
    source.close();
    if (!MapHeaderDeserialize(&source).isErr()) { return 11; }
    return 0;
}
