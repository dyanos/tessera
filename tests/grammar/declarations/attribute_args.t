[@Inline()] def add(x: Int): Int = x + 1
[@marker(code = 1, label = "demo")] def run(): Int = add(11)
def main(): Int = run() - 12
