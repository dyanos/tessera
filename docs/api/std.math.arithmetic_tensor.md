# Arithmetic tensors and integer derivatives

[Runnable example](../../examples/arithmetic_tensor_geometry.csec)

## Two sites at unit distance

Import `std.math.arithmetic_tensor` to work with a two-leg integer tensor
whose legs have dimension two. The coordinates are in row-major order.

```tessera
import std.math.arithmetic_tensor

def main(): Int {
    val a = new ArithmeticTensor(8, 0, 0, 9);
    val b = new ArithmeticTensor(1, 0, 0, 1);
    val product = a ⊗ b;
    val sum = a ⊕ b;
    println(product.measure(2, 1.0).rankModP);
    println(sum.measure(2, 1.0).rankModP);
    return 0;
}
```

- `a.smith()` returns nonnegative Smith factors in divisibility order, padded with zero. `rank()` counts nonzero factors and `rankAt(p)` counts those nonzero modulo the prime.
- `a ⊗ b` is a Kronecker product. `a ⊕ b` is a block diagonal direct sum. Both produce a lazy 4×4 `BlockTensor` from two 2×2 inputs. Use zero-based `entry(i, j)` with indices inside the matrix.
- `measure(p, scale)` takes a prime and a positive finite scale. It returns `rank`, `rankModP`, `local` and `logNorm`. Use `geometric()` and `loss()` on nonzero tensors. The zero tensor has rank zero and logarithmic values of negative infinity. Its loss is undefined.

For nonzero Smith factors $d_j$ and rank $q$, the geometric value is $\log q$.
The local value is $\log\sum_j p^{-\lambda v_p(d_j)}$.
The loss is geometric minus local. The sum of losses over primes is at most
$\lambda\log\|A\|_F$. See the matrix comparison in the
[OpenAI preprint, introduction](https://github.com/openai/math/tree/main/preprints/Simultaneous-adelic-comparison-and-arithmetic-tensor-geometry-December-14-2026).
The example uses $\mathrm{diag}(8,9)$, whose Smith factors are 1 and 72.
Only 2 and 3 contribute, so at scale 1 the loss is $\log(16/9)+\log(9/5)=\log(3.2)$.
The implementation uses Int entries, Long minors and Double logarithms.

## Multiplicity and arithmetic derivative

`std.math.valuation` provides `primeMultiplicity(n, p)` for a supplied prime.
For nonzero signed integers it counts the powers of p dividing n. For zero,
the return value -1 denotes infinite multiplicity.

```tessera
import std.math.arithmetic_derivative

def main(): Int {
    val two = arithmeticPrime(2);
    val three = arithmeticPrime(3);
    val twelve = two * two * three;
    println(∂twelve);
    return 0;
}
```

Use `arithmeticZero()`, `arithmeticOne()`, `arithmeticPrime(p)`, unary minus
and multiplication to construct an `ArithmeticInteger` from known factors.
The pair stores the integer and its derivative. All intermediate values must
fit in Long. The raw constructor trusts both arguments.

The [arithmetic derivative](https://mathworld.wolfram.com/ArithmeticDerivative.html)
uses $D(0)=D(1)=0$, $D(p)=1$, $D(-n)=-D(n)$ and the product rule.
It does not distribute over addition. This convention is independent of the
matrix comparison and the [abc preprint](https://github.com/openai/math/tree/main/preprints/The-abc-conjecture-December-11-2026).
