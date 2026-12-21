# std.symbolic

[Standard library](README.md) · [Source](../../lib/std/symbolic.csec)

Build immutable expressions using `Long` handles. Zero means an invalid or unsupported expression. Numeric constants use floating point. The `csec_sym_*` bindings implement the functions below.

```tessera
import std.symbolic

def main(): Int {
    val f = sym("x^3 + 2*x");
    if (f == 0) { return 1; }
    val slope = diff(f, "x");
    if (evalAt(slope, "x", 2.0) != 14.0) { return 2; }
    return 0;
}
```

## Expression construction

| Signature | Behavior |
| --- | --- |
| `sym(text: String): Long` | Parse infix notation with `^` for powers. Syntax errors return zero. |
| `symVar(name: String): Long` | Create a variable by name. |
| `symNum(value: Double): Long` | Create a numeric constant. |
| `symAdd(a: Long, b: Long): Long` | Build `a + b`. |
| `symSub(a: Long, b: Long): Long` | Build `a - b`. |
| `symMul(a: Long, b: Long): Long` | Build `a * b`. |
| `symDiv(a: Long, b: Long): Long` | Build `a / b`. |
| `symPow(a: Long, b: Long): Long` | Build `a ^ b`. |
| `symNeg(a: Long): Long` | Negate `a`. |
| `symApply(function: String, a: Long): Long` | Apply `sin`, `cos`, `tan`, `exp`, `ln`, `sqrt` or `abs`. |

## Transformations and evaluation

| Signature | Behavior |
| --- | --- |
| `simplify(e: Long): Long` | Reduce the expression with algebraic rules. |
| `expand(e: Long): Long` | Expand products and powers. |
| `diff(e: Long, variable: String): Long` | Differentiate and simplify. |
| `integrate(e: Long, variable: String): Long` | Find an antiderivative or return zero if no rule applies. |
| `subst(e: Long, variable: String, replacement: Long): Long` | Replace occurrences of the variable with an expression. |
| `evalAt(e: Long, variable: String, value: Double): Double` | Evaluate at one point. Remaining unbound variables yield NaN. |
| `evalWith(e: Long, bindings: String): Double` | Evaluate multiple bindings such as `x=1.5;y=2`. |

## Queries and rendering

| Signature | Behavior |
| --- | --- |
| `isNumber(e: Long): Boolean` | Test for a numeric constant. |
| `numberValue(e: Long): Double` | Read the numeric value after checking `isNumber`. |
| `symEquals(a: Long, b: Long): Boolean` | Check whether the difference simplifies to zero. This test cannot establish every identity. |
| `dependsOn(e: Long, variable: String): Boolean` | Test dependence on a variable. |
| `coefficient(e: Long, variable: String, degree: Int): Long` | Get the coefficient of the requested power in the expanded polynomial. |
| `degree(e: Long, variable: String): Int` | Get the polynomial degree or `-1` for a non-polynomial. |
| `solve(e: Long, variable: String): String` | Solve `e = 0` for linear or quadratic polynomials. Roots use `;` as separator and complex roots use `a+bi`. |
| `symText(e: Long): String` | Render infix text. |
| `symLatex(e: Long): String` | Render LaTeX. |
