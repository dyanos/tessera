[% ; def increment(n: Int): Int = n + 1; %]
def count(x: Int): Int
    requires input: x >= 0
    ensures result >= 0
{
    [% ; val ghost = increment(x); %]
    return x;
}
def main(): Int = count(0)
