template<class T>
struct Holder(value: T);

template<class T>
def identity(x: T): T = x

template<Long L, Short S, Byte B>
def total(): Int = L + S + B

template<Boolean Ready, Bool Active>
def enabled(): Boolean = Ready and Active

def main(): Int {
    val item = new Holder<Int>(5);
    if (identity(item.value) != 5 or identity<Int>(item.value) != 5) { return 1; }
    if (total<2, 3, 4>() != 9) { return 2; }
    if (!enabled<true, true>() or enabled<false, true>()) { return 3; }
    return 0;
}
