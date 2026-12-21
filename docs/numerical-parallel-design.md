# Numerical and Parallel Design Notes

Tessera targets numerical computing, data analysis, and modeling code that can
lower to CPU, SIMD, OpenMP, and GPU backends. This document records the near-term
language surface and the implementation rules needed to make that target honest.

## Current Baseline

- `Tensor<T, Dims...>` supports stack and heap construction, for example
  `Tensor<Float, 2, 3>(1.0)` and `new Tensor<Double, 2, 3>(0.0)`.
- `zerosLike(t)`, `onesLike(t)` and `fullLike(t, value)` preserve the input shape.
  Use `sum(t)` for a total and `sum(t, 0)` to reduce axis zero. The positional
  axis also works with `mean`, `max`, `min` and `prod`. See [Tensors](syntax.md#tensors).
- Tensor indexing and slicing support scalar axes and `start:end:step` slices.
- Whole-tensor arithmetic supports scalar broadcasting. Use `a @ b` for matrix
  multiplication. `argmin(t)` and `argmax(t)` return flat row-major indices.
- `map`, `pmap`, `filter`, and `reduce` exist for array-style collections.
- `pmap` accepts `cpu`, `simd`, `openmp`, and `gpu` policy names.
- `cpu` and `simd` lower to local loops; `simd` currently adds vectorization
  metadata.
- `openmp` lowers to an outlined callback and uses the native parallel loop
  runtime.
- `pmap(gpu, x <- xs) { x + 1; }` currently executes on the CPU.
  Omitting the policy also selects the CPU.
- Sequential `reduce(x <- xs, init) { ... }` names only the element.
  To name the accumulator, use `preduce(cpu, acc, x <- xs, 0) { acc + x; }`.

## Syntax Priorities

These are design proposals. Use the forms above for current programs.

1. Tensor literals and constructors:
   - `tensor([[1.0, 2.0], [3.0, 4.0]])`
   - `zeros<Double>(1024, 1024)`
   - `ones<Float>(n)`
   - `range(0, n, step=1)`
2. Named axis arguments such as `sum(x, axis=0)` and axis-aware `argmin` and `argmax`.
3. Broadcasting between same-rank tensors with equal or singleton dimensions.
4. Better reduce syntax:
   - prefer `reduce(acc, x <- xs, init) { acc + x }`
   - keep `$acc` only as a temporary compatibility form.
5. Pipeline syntax:
   - `xs |> filter(x <- _) { x > 0 } |> map(x <- _) { x * x }`

## Parallel API

The native compiler provides thread settings and backend queries:

- `parallelThreads()` reads the thread count.
- `setParallelThreads(4)` requests four threads.
- `parallelBackendAvailable("openmp")` checks platform availability.
- `parallelBackendImplemented("gpu")` returns zero while GPU lowering is unavailable.

Proposed extensions:

- `scan(policy, x <- xs, init) { ... }`
- `stencil(policy, i <- grid.shape) { ... }`
- `zipWith(policy, x <- xs, y <- ys) { ... }`

Current `preduce(policy, acc, x <- xs, init) { ... }` status:

- `cpu` is implemented as a deterministic reduction loop.
- `simd` is implemented as a deterministic reduction loop with vectorization
  metadata.
- `openmp` and `gpu` are reserved and rejected during semantic analysis until
  real parallel reduction lowering exists.

## Safety Rules

Parallel regions should reject or require explicit annotations for:

- writes to captured variables unless they are atomic or reductions.
- mutation through aliases that may overlap the input or output collection.
- calls to impure functions from `pmap`, `preduce`, `scan`, and GPU kernels.
- nested parallel regions unless the runtime has a defined scheduling policy.

Add `pure def`, `readonly`, `atomicAdd`, and explicit `reduction(op)` forms
before exposing high-level parallel modeling examples as production-ready.

## Tensor Runtime Requirements

The current tensor runtime stores data as `double*`. The runtime must move to a
dtype-aware layout before Tessera can correctly support `Tensor<Int, ...>`,
`Tensor<Float, ...>`, and `Tensor<Double, ...>` as distinct memory formats.

Required fields:

- rank
- dimensions
- element count
- dtype tag
- data pointer
- device placement tag

This is a prerequisite for GPU memory movement and dataframe column storage.
