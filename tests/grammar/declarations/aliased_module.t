import "../../stdlib/data/module_a.t" = service;
import std.math.real = real;

def main(): Int {
    if (service.answer() != 21) { return 1; }
    if (real.pi() < 3.14 or real.pi() > 3.15) { return 2; }
    return 0;
}
