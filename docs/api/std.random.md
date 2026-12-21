# std.random

[Standard library](README.md) · [Source](../../lib/std/random.csec)

Draw samples with xoshiro256**. Equal seeds reproduce the same sequence for the same calls. The shared generator uses a clock seed by default.

```tessera
import std.random

def main(): Int {
    val rng = newRng(7);
    val roll = rng.int(1, 7);
    println(roll);
    return 0;
}
```

## Generators and shared draws

| Signature | Behavior |
| --- | --- |
| `newRng(seed: Long): Rng` | Create an independent generator. |
| `sharedRng(): Rng` | Wrap the shared state (handle zero). |
| `setRandomSeed(seed: Long): Int` | Restart the shared sequence and return zero. |
| `random(): Double` | Draw uniformly from `[0, 1)`. |
| `randomInt(low: Long, high: Long): Long` | Draw a uniform integer from `[low, high)` or return `low` if `high <= low`. |
| `randomNormal(mean: Double = 0.0, sd: Double = 1.0): Double` | Draw a normal sample with standard deviation `sd`. |

## Rng methods

For in-place tensor sampling pass `rng.handle` as the fourth argument to `fillUniform(t, low, high, rng.handle)` or `fillNormal(t, mean, sd, rng.handle)`. Let the compiler drop a local generator automatically. Calling `drop()` explicitly as well can free the same state twice. The `csec_rng_*` declarations bind the native runtime.

| Signature | Behavior |
| --- | --- |
| `uniform(low: Double = 0.0, high: Double = 1.0): Double` | Scale a uniform sample to `[low, high)`. |
| `int(low: Long, high: Long): Long` | Use the same bounds as `randomInt`. |
| `normal(mean: Double = 0.0, sd: Double = 1.0): Double` | Sample a normal distribution. |
| `reseed(seed: Long): Int` | Restart this generator and return zero. |
| `chance(p: Double): Boolean` | Compare a uniform sample with `p` and return true if it is smaller. |
| `drop(): Int` | Release independent state once and return zero. Shared state remains available. |
