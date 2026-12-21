# std.autodiff

[Standard library](README.md) · [Source](../../lib/std/autodiff.csec)

Compute first derivatives by propagating a value `v` and tangent `d` together in `Dual(v: Double, d: Double)`. Put the dual operand on the left when mixing it with a scalar.

```tessera
import std.autodiff

def cubic(x: Dual): Dual = x * x * x - x * 2.0

def main(): Int {
    if (derivative(cubic, 2.0) != 10.0) { return 1; }
    return 0;
}
```

## Differentiation and roots

| Signature | Behavior |
| --- | --- |
| `derivative(f: (Dual) => Dual, x: Double): Double` | Return the slope at `x`. |
| `gradient2(f: (Dual, Dual) => Dual, x: Double, y: Double): (Double, Double)` | Return the partials in x, y order using two calls to `f`. |
| `gradient3(f: (Dual, Dual, Dual) => Dual, x: Double, y: Double, z: Double): (Double, Double, Double)` | Return the partials in x, y, z order using three calls to `f`. |
| `newton(f: (Dual) => Dual, x0: Double, steps: Int): Double` | Run at most `steps` Newton updates from `x0`. Stop at a zero derivative or a change below `1e-12`. Check the residual yourself because the last estimate can be unconverged. |

## Seeds and elementary functions

Each function preserves the derivative through the chain rule. Arithmetic uses `Double` and inherits its rounding and domain limits.

| Signature | Behavior |
| --- | --- |
| `variable(x: Double): Dual` | Seed the active variable with tangent one. |
| `constant(c: Double): Dual` | Seed a fixed value with tangent zero. |
| `dsin(x: Dual): Dual` | Sine in radians. |
| `dcos(x: Dual): Dual` | Cosine in radians. |
| `dexp(x: Dual): Dual` | Natural exponential. |
| `dlog(x: Dual): Dual` | Natural logarithm for positive inputs. |
| `dsqrt(x: Dual): Dual` | Square root. The derivative is singular at zero. |
| `dpow(x: Dual, n: Double): Dual` | Raise to a fixed exponent `n`. |
| `dtanh(x: Dual): Dual` | Hyperbolic tangent. |
| `dsigmoid(x: Dual): Dual` | Logistic sigmoid. |

## Dual methods

| Signature | Behavior |
| --- | --- |
| `operator +(o: Dual): Dual`<br>`operator +(c: Double): Dual` | Add values and tangents. Scalars have zero tangent. |
| `operator -(o: Dual): Dual`<br>`operator -(c: Double): Dual`<br>`operator -(): Dual` | Subtract the operand or negate both components with unary minus. |
| `operator *(o: Dual): Dual`<br>`operator *(c: Double): Dual` | Apply the product rule. |
| `operator /(o: Dual): Dual`<br>`operator /(c: Double): Dual` | Apply the quotient rule with a nonzero denominator. |
| `value(): Double` | Read `v`. |
| `derivative(): Double` | Read `d`. |
| `toString(): String` | Format both components as `Dual(v, d)`. |
