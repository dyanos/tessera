template<typename T>
struct Wrapper(value: T) {
    def operator *(rhs: Int): Int { return value * rhs; }
}

precedencegroup Join { higherThan: Multiplication; associativity: right; }
infix operator ⊗: Join;

template<typename T>
def operator *(a: Int, b: Wrapper<T>): Int { return a * b.value; }

template<typename T>
def operator ⊗(a: Wrapper<T>, b: Int): Int { return a.value + b; }

def operator -(a: Wrapper<Int>, b: Int): Int { return a.value - b; }
