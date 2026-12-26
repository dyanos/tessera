import std.memory;

unsafe region Status = std.memory.mmio(0x40001000, 4, ui32, ro);

def main(): Int {
    unsafe access(Status) {
        val status = Status.read(0x40001000);
    }
    return 0;
}
