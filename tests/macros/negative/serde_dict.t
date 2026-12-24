import macro std.serde;

[@Derive(Serialize)]
struct Record(values: Dict<Int, Int>) {}

def main(): Int = 0
