[%
    def positive(n: Int): Boolean = n > 0
    lemma trivial(n: Int) ensures n == n {}
%]

def checked(n: Int): Int
    requires valid: positive(n)
    cost O((n + 2) * n + 1)
    effects { IO, Random }
    [% def same(x: Int): Int = x; ensures equality: result == same(n); %]
    memory O(1) parallelizable
    decreases n
    { return n; }

class Test {
    def get(x: Int = 9): Int effects {} = checked(x)
}

def main(): Int {
    val obj = new Test();
    return obj.get() - 9;
}
