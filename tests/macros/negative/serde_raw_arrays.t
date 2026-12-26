import std.io;
import macro std.serde;

[@Derive(RawDeserialize)]
struct Ambiguous(first: Array<ui32>, second: Array<ui32>) {}
