# std.math.real

Use these helpers for double-precision arithmetic. Angles passed to trigonometric functions are in radians.

[Standard library](README.md) · [Source](../../lib/std/math/real.csec)

```tessera
import std.math.real

def main(): Int {
    println(hypot(3.0, 4.0));
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `def pi(): Double` | Circle constant pi. |
| `def euler(): Double` | Base of natural logarithms. |
| `def tau(): Double` | Twice pi. |
| `def goldenRatio(): Double` | Golden ratio. |
| `def approxEqual(a: Double, b: Double, tolerance: Double): Boolean` | Test whether the absolute difference is at most `tolerance * max(1, abs(a), abs(b))`. |
| `def hypot(x: Double, y: Double): Double` | Compute the square root of the sum of squares directly, so large inputs can overflow. |
| `def toRadians(degrees: Double): Double` | Convert degrees to radians. |
| `def toDegrees(radians: Double): Double` | Convert radians to degrees. |
| `def logBase(base: Double, x: Double): Double` | Compute log of x in the given base for positive x and positive base other than one. |
| `def cbrt(x: Double): Double` | Real cube root, including negative x. |
| `def nthRoot(x: Double, n: Int): Double` | Use positive n and an odd n for negative x. |
| `def lerp(a: Double, b: Double, t: Double): Double` | Compute `a + (b - a) * t`, extrapolating outside [0, 1]. |
| `def isFiniteReal(x: Double): Boolean` | Exclude infinities and NaN. |
