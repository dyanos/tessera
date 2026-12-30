# Tiny GPT-2 in Tessera

## Matrix equations

Start with `equationGPT` in [equations.csec](equations.csec). Read down to
`crossEntropy` for the forward pass, then follow the `Back` calls in reverse
order. Each row represents a token. A state object keeps the intermediate
tensors used by the corresponding backward method.

| Stage | Where to read |
|---|---|
| Embeddings, cross entropy and token selection | [output.csec](output.csec) |
| LayerNorm, self-attention projections, GELU, MLP and gradients | [equation_layers.csec](equation_layers.csec) |
| Per-head scores, softmax, value mixing and gradients | [attention.csec](attention.csec) |
| Optimized decoder and block functions | [model.csec](model.csec), [blocks.csec](blocks.csec) |
| Shape-specialized projections | [projections.csec](projections.csec) |

In a `math` block, each line is a formula. Use `:=` to bind an immutable
value in the enclosing function and `=` to write an existing variable or
slice. A single inline formula can still use `$...$`. For example, the
LayerNorm forward pass in [equation_layers.csec](equation_layers.csec)
uses `\mean_1` to reduce the feature axis and `\rsqrt` for the reciprocal
square root.

```ts
math {
    mu := \mean_1(x)
    xn := x - mu
    variance := \mean_1(xn * xn)
    inv := \rsqrt(variance + 0.00001)
    N := xn * inv
}
```

To [export the formulas](../../docs/math_latex.md) as LaTeX, run
`python scripts/math_latex.py examples/tiny_gpt/attention.csec -o attention.tex`.

A length-8 mean varies by row and a length-16 bias by column. When
both dimensions match, the row rule wins. Matrix products select the
built-in kernel. The two versions share [attention.csec](attention.csec).
Only [layout.csec](layout.csec) uses indexed writes to convert a token
window, construct one-hot rows and build the triangular mask.

```powershell
x64/Release/tess.exe --run -O2 examples/tiny_gpt/train_equations.csec
x64/Release/tess.exe --run -O2 examples/tiny_gpt/check_equations.csec
```

The first command trains the equation version. The second compares
loss, predicted ID and all 4,096 gradient entries with the optimized version
on a window that repeats a token.

## Contracts

Run `x64/Release/tess.exe --verify examples/tiny_gpt/score_contracts.csec`
with a Z3-enabled compiler. The separate scalar reference helpers require
non-NaN scores (`a == a` excludes NaN). Their postconditions specify the
maximum and the winning token ID, preserving the previous winner on ties.

Both models specify token IDs in 0–40, a nonnegative loss and a valid prediction.
The training functions require nonnegative step counts and declare `decreases steps`.
The in-place update requires a positive learning rate. Ordinary builds erase
contracts. Runtime assertions separately check token bounds, loss, prediction
and the in-place learning rate. The verifier cannot model tensor reductions
such as `min(ids)`, so the scalar proofs do not cover the whole network.

## Optimized version

Run from the repository root with a Release build. The demo uses a repeating
token sequence, trains with SGD and predicts the ninth token from the first eight.

```powershell
x64/Release/tess.exe --run -O2 examples/tiny_gpt/train.csec
x64/Release/tess.exe --run -O2 examples/tiny_gpt/check.csec
```

[train.csec](train.csec) is the entry point. Change the token vector and window
offset to train on another example. The final check in this smoke test expects
the original sequence's next token, 0. For other data, compare against `ids[8]`.

```ts
val w = initGPT(42);
val ids = trainingWindow(&sequence, 0);
val g = $\nabla_{w} loss(w, ids)$;
val next = $w - 0.05 g$;
```

The training example uses a recursive 100-step fit to keep the update visible.
For longer runs use `trainStep` in a training loop to avoid recursion depth.
The `\nabla` notation calls the corresponding named `lossGradient` function.
The model includes the derivative rule. Adding an arbitrary new loss still
requires implementing its rule.

The window holds nine token IDs in 0–40 and supplies eight shifted targets.
`evaluate` returns mean cross entropy. `trainStep` returns the pre-update loss.
`predictNext` takes an eight-token tensor and returns the greedy ID. For a custom
optimizer, allocate `var g = new Tensor<Double, 4096>()` once and call
`lossGrad(&model, &ids, &mut g)`. It overwrites all gradients without updating
the weights.

## Model and equations

This is a randomly initialized one-block GPT-2-style decoder, with two heads of
width 8, learned positions, pre-LayerNorm, a 16→64→16 GELU MLP, residuals, final
normalization and a tied output projection. No tokenizer, pretrained checkpoint,
dropout or KV cache is required. The example tests fitting one window, without
measuring generalization.

[model.csec](model.csec) and [layers.csec](layers.csec) express matrix operations
as executable formulas. Each head adds a mask with −1e30 above the diagonal
and subtracts the row maximum before exponentiation.

```ts
math {
    q := W_q u
    k := W_k u
    v := W_v u
}
```

After slicing out one head, [attention.csec](attention.csec) computes
its masked scores and stores the probabilities for backpropagation.
The postfix `'` transposes a matrix, just like `^{\top}`.

```ts
math {
    S := Q K' / \sqrt{8.0} + M
    P := \softmax_1(S)
    p[h,:,:] = P
    y[:,h*8:h*8+8] = P V
}
```

The projection objects contain weights and biases. With row-major token
batches, the mathematical application `W_q u` computes `u @ weight + bias`
and borrows `u` so that K and V can reuse it. For ordinary tensors `A B`
is matrix multiplication, `A * B` (or `A \odot B`) is elementwise and `A \otimes B` is the
outer tensor product. Separate names with a space. `AB` is one identifier.

The backward pass is explicit reverse-mode differentiation. Attention uses
`dP = dY V^{\top}` and `dS = P \odot (dP - projection) / \sqrt{8}`,
where the projection sums `P \odot dP` over each row.
The tied vocabulary gradient adds the projection gradient and every occurrence
of the input token via `dl^{\top} F + tokens^{\top} dx`.
The gradient test perturbs each parameter by ±1e-5, checks central differences
against the analytic gradient and checks masking and head isolation. Maximum
absolute error was 9.44e-10 with a repeated token. On the training example
loss fell from 3.730862 to 0.052237 after 100 steps.

| Flat FP64 offsets, end excluded | Contents |
|---|---|
| 0–656, 656–784 | Token and position embeddings |
| 784–880 | Three sets of LayerNorm scale offsets and biases |
| 880–1904 | Query, key, value and output weights |
| 1904–3952 | MLP expansion and contraction |
| 3952–4096 | Attention and MLP biases |

## Dispatch and timings

[std.matmul](../../lib/std/matmul.csec) checks static shape predicates by default.
`--experimental-dispatch` additionally enables `requires fast == true`. Set the optional third argument to `false` to use
the general implementation. Add `--trace-dispatch` to inspect the chosen
function. The ordinary `@` runtime still decides whether a GPU is available.

- With M and N at least 32, K at least 16 and MKN at least 16,777,216, the
  higher priority implementation uses the existing tiled GPU path when available.
- Other proven shapes with N at least 4 use a contiguous CPU i-k-j loop with
  four FP64 lanes and a scalar tail under the default device policy.
- Unproved cases and narrow outputs retain the general implementation.

```powershell
python scripts/benchmark_matmul.py
x64/Release/tess.exe --run -O2 --no-dispatch examples/tiny_gpt/bench_windows.csec
x64/Release/tess.exe --run -O2 examples/tiny_gpt/bench_windows.csec
```

Windows Release, AMD Radeon 890M host. Each pair of model outputs gives
microseconds per forward evaluation and per training step, respectively.
One warm-up batch precedes five timed batches of 2,000 evaluations and
1,000 SGD updates. Model rows report the median of ten batches across two
runs with the order reversed. Timings exclude JIT startup. The matrix benchmark uses
five calibrated batches and checks the dispatch trace and actual GPU launches.

| Operation | General µs | Selected µs | Selected device |
|---|---:|---:|---|
| 8×16×16 | 1.89 | 1.40 | CPU |
| 8×16×64 | 5.37 | 2.81 | CPU |
| 16×8×16 | 1.98 | 1.46 | CPU |
| 8×64×16 | 6.59 | 3.33 | CPU |
| 32³ | 23.93 | 10.74 | CPU |
| 64³ | 208.98 | 65.43 | CPU |
| 128³ | 1812.50 | 523.44 | CPU |
| 256³ | 1093.75 | 1906.25 | GPU |
| 512³ | 5125.00 | 5562.50 | GPU |
| Model forward | 76 | 71.5 | CPU |
| Model training step | 195.5 | 189.5 | CPU |

Both large square cases used the same GPU kernel in both modes. No speedup
was observed at these sizes. The earlier scalar-loop model took 126 µs per
selected training step in a separate run. The final version materializes
projections, head matrices and reductions and uses the gradient expression.
The comparison includes these differences in work and run variability.
The matrix benchmark compares registered calls. Direct juxtaposed products
such as the attention scores use the built-in matrix path in both modes.

## Usability review

A caller can train, evaluate, or predict without managing the flat layout or
choosing a backend. Window length, vocabulary, offsets and per-shape helpers are
fixed. Changing width requires editing several functions. Some input copies
materialize known shapes for dispatch because a borrowed parameter alone does
not carry the necessary shape proof. These copies and temporary matrices are
the main usability and performance costs of this version. The explicit gradient
formulas are inspectable, but a new layer still needs its own backward pass.
