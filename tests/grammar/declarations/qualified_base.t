class Scope {
    struct Base(code: Int);
    class Parent(value: Int) { def base(): Int = value }
}
struct Tag(id: Int) extends Scope.Base(code = id);
class Child(value: Int) extends Scope.Parent {}
def main(): Int {
    val tag = new Tag(5);
    val child = new Child(9);
    if (tag.code != 5 or child.base() != 9) { return 1; }
    return 0;
}
