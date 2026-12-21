# std.math.complex

The native compiler provides the value type `Complex` with fields `.re` and `.im` and arithmetic operators. This module adds constructors and functions.

[Standard library](README.md) · [Source](../../lib/std/math/complex.csec)

```tessera
import std.math.complex

def main(): Int {
    val z = complex(3.0, 4.0);
    println(cabs(z));
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `def complex(re: Double, im: Double): Complex` | Build a number from real and imaginary components. |
| `def imaginaryUnit(): Complex` | Return i. |
| `def imaginary(b: Double): Complex` | Return b times i. |
| `def realPart(z: Complex): Double` | Read the real component. |
| `def imagPart(z: Complex): Double` | Read the imaginary component. |
| `def conj(z: Complex): Complex` | Negate the imaginary component. |
| `def cabs(z: Complex): Double` | Magnitude. |
| `def cnorm(z: Complex): Double` | Squared magnitude. |
| `def carg(z: Complex): Double` | Phase in radians in (-pi, pi], with zero at the origin. |
| `def polar(r: Double, theta: Double): Complex` | Build from radius and angle in radians. |
| `def cscale(z: Complex, k: Double): Complex` | Multiply both components by k. |
| `def cneg(z: Complex): Complex` | Negate both components. |
| `def cexp(z: Complex): Complex` | Complex exponential. |
| `def clog(z: Complex): Complex` | Principal natural logarithm for nonzero z. |
| `def csqrt(z: Complex): Complex` | Principal square root. |
| `def cpowInt(z: Complex, n: Int): Complex` | Integer power by repeated squaring, using the reciprocal for negative n. |
| `def cpow(z: Complex, w: Complex): Complex` | Principal power via `cexp(w * clog(z))`. |
| `def csin(z: Complex): Complex` | Complex sine. |
| `def ccos(z: Complex): Complex` | Complex cosine. |
| `def capprox(a: Complex, b: Complex, tolerance: Double): Boolean` | Compare the magnitude of the difference against an inclusive absolute tolerance. |
