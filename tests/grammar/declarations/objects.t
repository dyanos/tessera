external struct Foreign(code: Int);
object Sample = 21
object Service { def call(): Int = 10 }
def main(): Int = Service.call() - 10
