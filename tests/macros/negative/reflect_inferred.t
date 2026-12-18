import macro "../modules/reflect.t";

[@Derive(Validate)]
struct Implicit(x: Int) {
    val y = 1;
}

def main(): Int = 0
