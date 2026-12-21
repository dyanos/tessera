# std.math.constants

Import these bindings for use inside math expressions. The real constants use `Double` arithmetic and the imaginary unit is a `Complex` value.

[Standard library](README.md) · [Source](../../lib/std/math/constants.csec)

```tessera
import std.math.constants

def main(): Int {
    val circumference = $2 * \pi$;
    println(circumference);
    return 0;
}
```

## Constants

| Signature | Behavior |
| --- | --- |
| `val $\pi$` | Circle constant pi. |
| `val $\e$` | Base of natural logarithms. |
| `val $\phi$` | Golden ratio. |
| `val $\gamma$` | Euler-Mascheroni constant. |
| `val $\tau$` | Twice pi. |
| `val $\infty$` | Positive infinity. |
| `val $\i$` | Imaginary unit. |
