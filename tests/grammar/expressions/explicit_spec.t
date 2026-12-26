[%
    def below(n: Int): Boolean = n < 5
    lemma tiny(n: Int) [% requires n == 0 ensures below(n) %] {}
%]
def total(n: Int): Int
[% def zero(): Int = 0 requires n >= zero() %]
{
    [% val start = zero(); assert(start == 0); %]
    var x = 0;
    while (x < n) [% invariant bounds: 0 <= x and x <= n; decreases left: n - x; %] {
        x += 1;
    }
    for (i <- 0 until 3) invariant lower: x >= n {
        x += 1;
    }
    return x;
}
def main(): Int {
    if (total(5) != 8) { return 1; }
    return 0;
}
