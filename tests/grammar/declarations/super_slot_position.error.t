class Base(id: Int) {
    def get(): Int = id
}
class Child(value: Int, id: Int) extends Base {
    def read(): Int = super.id
}
def main(): Int = new Child(1, 33).read()
