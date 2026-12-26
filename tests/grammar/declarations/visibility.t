private def compute(x: Int): Int = x + 1
public def evaluate(x: Int): Int = compute(x) * 2
def main(): Int = evaluate(20) - 42
