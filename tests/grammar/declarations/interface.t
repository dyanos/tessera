interface Tag {
    def value(): Int;
    def read(): Int effects {} = value()
}
enum Number implements Tag {
    One; Two
    def value(): Int = 1
}
def main(): Int {
    val n: Tag = Number.One;
    return n.read() - 1;
}
