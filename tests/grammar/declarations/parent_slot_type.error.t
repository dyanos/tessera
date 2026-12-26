class Base(id: Int) {
    def get(): Int = id
}
class Child(label: String) extends Base {}
def main(): Int = new Child("abc").get()
