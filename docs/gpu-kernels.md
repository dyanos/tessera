# Tensor GPU kernels

The native compiler lowers pure elementwise arithmetic to a shared sequence of
input loads, constants and operations. It emits both a fused LLVM loop and an
OpenCL expression. The runtime loads the system OpenCL driver on demand, selects
an FP64 GPU and caches up to 64 kernels per process. AMD and NVIDIA use this same
path. The self-hosted compiler does not implement the new builtin.

```ts
def main(): Int {
    val a = new Tensor<Double, 257>(2.0);
    val b = new Tensor<Double, 257>(4.0);
    val average = (a + b) * 0.5;
    val shifted = gpuKernel(a, b, [](x: Double, y: Double, i: Double) -> {
        return (y - x) * 0.5 + i;
    });
    if (sum(average) != 771.0 or sum(shifted) != 33153.0) { return 1; }
    return 0;
}
```

Automatic fusion recognizes tensor identifiers, numeric literals and binary
`+`, `-`, `*`, `/` within a single expression. Repeated identifiers share an input.
Calls, scalar variables and literal-only binary subtrees break fusion. The explicit
lambda supports unary minus as well. Each invocation writes a fresh, equally
shaped output. The optional last argument is the flat index converted to Double.
There are no arbitrary memory writes, barriers or user-defined work groups.
Reductions such as `sum` still run on the CPU.

Matrix multiplication (`@`) uses 16×16 work groups, padded local arrays, and
an output tile of 32×32 by default. Each thread accumulates four FP64 values.
Partial tiles are zero padded, with guarded stores. Both kernel families disable
floating-point contraction. Device buffers are reused, with inputs uploaded and
results read back synchronously on every call. No device pointers escape to the host.

## Execution policy

Set variables before starting the program. The runtime chooses one device per process.

| Variable | Behavior |
|---|---|
| `TESS_GPU` | Default `auto` falls back to CPU. `off` selects CPU. `force` makes failed dispatches fatal for eligible kernels. Unsupported expressions retain ordinary lowering. |
| `TESS_GPU_VENDOR` | `amd`, `nvidia`, or a case-sensitive OpenCL vendor substring. Unset selects the first compatible device. |
| `TESS_GPU_MIN_ELEMENTS` | Replace the automatic elementwise size and operation thresholds with this minimum element count. |
| `TESS_GPU_TRACE=1` | Print the selected device and launch status to stderr. |
| `TESS_GPU_PROFILE=1` | Measure device kernel time using OpenCL events. |
| `TESS_GPU_TILE` | Matrix output tile width, 16, 32 or 64. |
| `TESS_GPU_LOCAL` | Elementwise local size, 0 (driver), 32, 64, 128 or 256. |
| `TESS_GPU_UNROLL` | Elements per work item, 1 (default), 2, 4 or 8. |

Auto mode tries explicit kernels at every nonempty size. Ordinary elementwise
expressions need at least 262,144 elements and 32 operations. Matrix products need
at least 32 rows and columns, inner dimension 16 and 16,777,216 multiply-add pairs.
These are heuristics. Device initialization and kernel compilation can dominate
one-shot calls. Use `parallelBackendAvailable("tensor-gpu")` to probe the device.

## Reproduce on Windows

```powershell
python tests/run_gpu.py x64/Release/tess.exe --device amd
$env:TESS_GPU_VENDOR = "amd"
$env:TESS_GPU_PROFILE = "1"
python scripts/benchmark_gpu.py x64/Release/System.Native.dll --repeat 15
```

Use `nvidia` for both vendor settings on NVIDIA. The test checks actual launch
counts, CPU fallback, forced failure and invalid kernels. The benchmark calls
the runtime directly and compares all output elements with optimized single-thread
C++ loops. It reports initialization, first call, warm median including transfers,
and optionally the kernel event time. The CPU baselines use neither BLAS nor threads.

On a Windows Radeon 890M (gfx1150), one 15-repeat run measured the following
medians in milliseconds. The maximum absolute error was zero for these inputs.

| FP64 operation | CPU | GPU with transfers | Kernel only |
|---|---:|---:|---:|
| Average of 1,048,576 pairs | 0.701 | 2.074 | 0.253 |
| 512×512 product | 12.451 (i-k-j), 284.157 (i-j-k) | 4.212 | 3.344 |

Two separate GPU calls for the average took 3.420 ms. GPU initialization took
366 ms and the first matrix call took another 114 ms in the initialized process.
Clock and power state affected repeated arithmetic timings. The default tile
uses 32 because the 64 tile showed little change and a higher first-call cost.

## Apple silicon

With MLX installed, run `python scripts/benchmark_gpu.py --mlx --repeat 15` for
a separate FP32 experiment. It compares compiled, device-resident MLX operations
with MLX CPU results and synchronizes each sample with `mx.eval`. These timings
exclude host transfers. [MLX limits float64 to the CPU](https://ml-explore.github.io/mlx/build/html/python/data_types.html).
Tessera preserves Double precision and falls back to LLVM on systems without an
FP64 OpenCL GPU. MLX is not wired into the native runtime.
