import macro "../modules/reflect.t";

[@Derive(Validate)]
struct Size(width: Int, label: String, height: Int) {}

def main(): Int {
    if (SizeValidate(new Size(3, "ok", 4)) != "") { return 1; }
    if (SizeValidate(new Size(-1, "both", -2)) != "width") { return 2; }
    if (SizeValidate(new Size(2, "one", -3)) != "height") { return 3; }
    return 0;
}
