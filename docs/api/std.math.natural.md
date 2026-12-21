# std.math.natural

Use `Nat` for arbitrary-precision nonnegative integers. The underlying `csec_bigint_*` functions are runtime bindings.

[Standard library](README.md) · [Source](../../lib/std/math/natural.csec)

```tessera
import std.math.natural

def main(): Int {
    println(natToString(binomial(10, 3)));
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `def natDiv(a: Nat, b: Nat): Nat` | Integer quotient, zero for a zero divisor. |
| `def natMod(a: Nat, b: Nat): Nat` | Remainder, zero for a zero divisor. |
| `def natPow(base: Nat, exponent: Int): Nat` | Raise to a nonnegative exponent. |
| `def natGcd(a: Nat, b: Nat): Nat` | Greatest common divisor. |
| `def natLcm(a: Nat, b: Nat): Nat` | Least common multiple. |
| `def natSqrt(a: Nat): Nat` | Floor of the square root. |
| `def isPrime(a: Nat): Boolean` | Primality test, probabilistic for very large values. |
| `def digitCount(a: Nat): Int` | Number of decimal digits. |
| `def natToLong(a: Nat): Long` | Convert to a fixed-width integer, so keep the input within the Long range. |
| `def natToDouble(a: Nat): Double` | Convert to floating point with possible rounding. |
| `def natToString(a: Nat): String` | Decimal representation. |
| `def factorial(n: Int): Nat` | Product of integers from one through n for nonnegative n. |
| `def binomial(n: Int, k: Int): Nat` | Exact number of k-element subsets, zero for k outside [0, n]. |
| `def fibonacci(n: Int): Nat` | Fibonacci number starting with F(0) = 0 and F(1) = 1. |
| `def nextPrime(n: Nat): Nat` | First prime strictly greater than n. |
