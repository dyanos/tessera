import macro std.reflect;

[@Derive(Reflect)]
struct Entry(id: Int, var label: String = "anon") {
    val version: Int = 1;
    var clicks = 0;
    def seen(): Boolean = clicks > 0
}

[@Derive(Reflect)]
struct EmptyRecord {}

def main(): Int {
    if (EntryTypeName() != "Entry" or EntryParentName() != "") { return 1; }
    if (EntryFieldCount() != 4 or EntryConstructorCount() != 2) { return 2; }
    for (i <- 0 until EntryFieldCount()) {
        if (EntryFieldIndex(EntryFieldName(i)) != i) { return 3; }
    }
    if (EntryFieldType(1) != "String" or EntryFieldName(2) != "version") { return 4; }
    if (EntryFieldIsMutable(0) or !EntryFieldIsMutable(1)) { return 5; }
    if (EntryFieldHasDefault(0) or !EntryFieldHasDefault(1)) { return 6; }
    if (EntryFieldIsMutable(2) or !EntryFieldHasDefault(2)) { return 7; }
    if (!EntryFieldIsMutable(3) or EntryFieldType(3) != "") { return 8; }
    if (EntryFieldName(-1) != "" or EntryFieldType(4) != "") { return 9; }
    if (EntryFieldIndex("seen") != -1 or EntryFieldIsMutable(4)) { return 10; }
    if (EmptyRecordFieldCount() != 0 or EmptyRecordFieldIndex("id") != -1) { return 11; }
    return 0;
}
