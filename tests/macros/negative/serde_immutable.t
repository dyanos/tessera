import macro std.serde;

[@Derive(Deserialize)]
struct Record(id: Int) {
    val revision: Int = 1;
}

def main(): Int = 0
