import argparse
import ctypes as c
import json
import os
import subprocess
import sys
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory
from time import perf_counter_ns


PTR = c.POINTER(c.c_double)
MATRIX_ARGS = [c.c_int64] * 3 + [PTR] * 3
ADD = b"(x0[i]+x1[i])"
SCALE = b"(x0[i]*0.5)"
AVERAGE = b"(" + ADD + b"*0.5)"
DISCOUNT = b"x1[i]"
for _ in range(32):
    DISCOUNT = b"(x1[i]+(x0[i]*" + DISCOUNT + b"))"


def compile_cpu(folder):
    source = """
    #ifdef _WIN32
    #define API extern "C" __declspec(dllexport)
    #else
    #define API extern "C"
    #endif
    API void init(long long n, double *x, double *y) {
        for (long long i=0; i<n; ++i) {
            x[i] = ((i*47+n)%1999-999)/1001.0;
            y[i] = ((i*83+n)%997-498)/499.0;
        }
    }
    API void matmul(long long m, long long k, long long n, const double *a,
                    const double *b, double *__restrict out) {
        for (long long i=0; i<m; ++i) {
            for (long long j=0; j<n; ++j) {
                double sum = 0.0;
                for (long long h=0; h<k; ++h) sum += a[i*k+h] * b[h*n+j];
                out[i*n+j] = sum;
            }
        }
    }
    API void matmul_ikj(long long m, long long k, long long n, const double *a,
                        const double *b, double *__restrict out) {
        for (long long i=0; i<m; ++i) {
            for (long long j=0; j<n; ++j) out[i*n+j] = 0.0;
            for (long long h=0; h<k; ++h) {
                const double x = a[i*k+h];
                for (long long j=0; j<n; ++j) out[i*n+j] += x * b[h*n+j];
            }
        }
    }
    """
    for name, expr in (("average", AVERAGE), ("discount", DISCOUNT)):
        source += f"""
        API void {name}(long long n, const double *x0, const double *x1, double *__restrict out) {{
            for (long long i=0; i<n; ++i) out[i] = {expr.decode()};
        }}
        """
    (folder / "cpu.cpp").write_text(source, encoding="ascii")
    if os.name == "nt":
        setup = Path(__file__).with_name("msvc_env.bat").resolve()
        path = folder / "cpu.dll"
        arch = "/arch:AVX2" if c.windll.kernel32.IsProcessorFeaturePresent(40) else ""
        cmd = (f'call "{setup}" x64 && cl /nologo /O2 {arch} /fp:precise /LD '
               f'"{folder / "cpu.cpp"}" /Fo"{folder / "cpu.obj"}" /Fe"{path}" '
               f'/link /IMPLIB:"{folder / "cpu.lib"}"')
        subprocess.run(cmd, shell=True, check=True, stdout=sys.stderr)
    else:
        path = folder / "cpu.so"
        subprocess.run([os.getenv("CXX", "c++"), "-O3", "-march=native", "-ffp-contract=off",
                        "-shared", "-fPIC", "cpu.cpp", "-o", path], cwd=folder, check=True)
    cpu = c.CDLL(str(path))
    cpu.matmul.argtypes = MATRIX_ARGS
    cpu.matmul.restype = None
    cpu.matmul_ikj.argtypes = MATRIX_ARGS
    cpu.matmul_ikj.restype = None
    for fn, argc in ((cpu.init, 2), (cpu.average, 3), (cpu.discount, 3)):
        fn.argtypes = [c.c_int64] + [PTR] * argc
        fn.restype = None
    return cpu


def runtime(path):
    gpu = c.CDLL(str(path.resolve(strict=True)))
    gpu.csec_gpu_eval.argtypes = [c.c_char_p, c.c_int64, c.c_int32, c.POINTER(PTR), PTR]
    gpu.csec_gpu_eval.restype = c.c_int32
    gpu.csec_gpu_launches.restype = c.c_int64
    if hasattr(gpu, "csec_gpu_matmul"):
        gpu.csec_gpu_matmul.argtypes = MATRIX_ARGS
        gpu.csec_gpu_matmul.restype = c.c_int32
    if hasattr(gpu, "csec_gpu_last_ns"):
        gpu.csec_gpu_last_ns.restype = c.c_int64
    return gpu


def measure(gpu, label, action, repeats, expected_launches, out, ref):
    c.memset(out, 255, c.sizeof(out))
    start = gpu.csec_gpu_launches()
    samples, kernels = [], []
    for attempt in range(repeats + 1):
        before = perf_counter_ns()
        action()
        samples.append(perf_counter_ns() - before)
        if attempt and expected_launches == 1 and hasattr(gpu, "csec_gpu_last_ns"):
            kernels.append(gpu.csec_gpu_last_ns())
    launches = gpu.csec_gpu_launches() - start
    if launches != expected_launches * len(samples):
        raise RuntimeError(f"Unexpected GPU launch count for {label}: {launches}")
    error = 0.0
    for i, (a, b) in enumerate(zip(out, ref)):
        delta = abs(a - b)
        if not delta <= 1e-12 * max(1.0, abs(b)):
            raise ValueError(f"{label}[{i}] = {a}, expected {b}")
        error = max(error, delta)
    row = dict(first_ms=samples[0] / 1e6, median_ms=median(samples[1:]) / 1e6,
               launches=launches, max_abs_error=error)
    if kernels and min(kernels) > 0:
        row["kernel_ms"] = median(kernels) / 1e6
    return row


def matrix(cpu, gpu, m, k, n, repeats):
    size = max(m, n) * k
    a, b = (c.c_double * size)(), (c.c_double * size)()
    out, ref = (c.c_double * (m * n))(), (c.c_double * (m * n))()
    cpu.init(size, a, b)
    cpu.matmul(m, k, n, a, b, ref)

    def launch():
        if gpu.csec_gpu_matmul(m, k, n, a, b, out) != 1:
            raise RuntimeError(f"GPU matrix product failed at {m}x{k}x{n}")

    results = {
        "cpu_ijk": measure(gpu, "cpu_ijk", lambda: cpu.matmul(m, k, n, a, b, out), repeats, 0, out, ref),
        "cpu_ikj": measure(gpu, "cpu_ikj", lambda: cpu.matmul_ikj(m, k, n, a, b, out), repeats, 0, out, ref),
        "gpu_matmul": measure(gpu, "gpu_matmul", launch, repeats, 1, out, ref),
    }
    for row in results.values():
        row["GFLOP_s"] = 2 * m * k * n / (row["median_ms"] * 1e6)
    return results


def benchmark(cpu, gpu, n, repeats):
    x, y, tmp, out, ref = [(c.c_double * n)() for _ in range(5)]
    cpu.init(n, x, y)
    pair, single = (PTR * 2)(x, y), (PTR * 1)(tmp)
    plans = {
        "cpu_average": (cpu.average, []),
        "gpu_fused": (cpu.average, [(AVERAGE, pair, out)]),
        "gpu_separate": (cpu.average, [(ADD, pair, tmp), (SCALE, single, out)]),
        "cpu_discount": (cpu.discount, []),
        "gpu_discount": (cpu.discount, [(DISCOUNT, pair, out)]),
    }
    results = {}
    for label, (fn, calls) in plans.items():
        fn(n, x, y, ref)

        def launch():
            if calls:
                for expr, inputs, target in calls:
                    if gpu.csec_gpu_eval(expr, n, len(inputs), inputs, target) != 1:
                        raise RuntimeError(f"{label} failed at count {n}")
            else:
                fn(n, x, y, out)
        row = measure(gpu, label, launch, repeats, len(calls), out, ref)
        row["effective_GB_s"] = 24 * n / (row["median_ms"] * 1e6)
        results[label] = row
    return results


def mlx_experiment(args):
    import mlx.core as mx

    mx.set_default_device(mx.gpu)

    def discount(x, y):
        acc = y
        for _ in range(32):
            acc = y + x * acc
        return acc

    report = dict(backend="MLX GPU", dtype="float32", repeats=args.repeat, results={})

    def measure_mlx(label, function, x, y):
        mx.eval(x, y)
        compiled = mx.compile(function)
        times = []
        for _ in range(args.repeat + 1):
            start = perf_counter_ns()
            result = compiled(x, y)
            mx.eval(result)
            times.append((perf_counter_ns() - start) / 1e6)
        with mx.stream(mx.cpu):
            reference = function(x, y)
            if not mx.allclose(reference, result, rtol=1e-4, atol=1e-4).item():
                raise ValueError(f"MLX CPU and GPU disagree on {label}")
            error = mx.max(mx.abs(reference - result)).item()
        report["results"][label] = dict(first_ms=times[0], median_ms=median(times[1:]), max_abs_error=error)

    if not args.matrix_only:
        i = mx.arange(args.count)
        x = ((i * 47) % 1999 - 999).astype(mx.float32) / 1001.0
        y = ((i * 83) % 997 - 498).astype(mx.float32) / 499.0
        report["count"] = args.count
        measure_mlx("average", lambda x, y: (x + y) * 0.5, x, y)
        measure_mlx("discount", discount, x, y)
    if not args.elementwise_only:
        n = report["matrix_size"] = args.matrix_size
        i = mx.arange(n * n).reshape(n, n)
        a = ((i % 31) - 15).astype(mx.float32) / 16.0
        b = ((i % 19) - 9).astype(mx.float32) / 16.0
        measure_mlx("matmul", lambda x, y: x @ y, a, b)
    print(json.dumps(report, indent=2))


def main():
    parser = argparse.ArgumentParser(description="Benchmark synchronous FP64 tensor kernels against single-thread C++.")
    parser.add_argument("runtime", type=Path, nargs="?")
    parser.add_argument("--mlx", action="store_true", help="Run a separate MLX float32 experiment on Apple silicon")
    parser.add_argument("--count", type=int, default=1048576)
    parser.add_argument("--repeat", type=int, default=9)
    parser.add_argument("--matrix-size", type=int, default=512)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--matrix-only", action="store_true")
    group.add_argument("--elementwise-only", action="store_true")
    args = parser.parse_args()
    if min(args.count, args.repeat, args.matrix_size) < 1:
        parser.error("count, repeat and matrix-size must be positive")
    if args.mlx:
        return mlx_experiment(args)
    if not args.runtime:
        parser.error("provide a runtime library or --mlx")
    os.environ["TESS_GPU"] = "force"
    gpu = runtime(args.runtime)
    with TemporaryDirectory() as folder:
        cpu = compile_cpu(Path(folder))
        try:
            start = perf_counter_ns()
            if not gpu.csec_gpu_available():
                raise RuntimeError("No compatible GPU available")
            init_ms = (perf_counter_ns() - start) / 1e6
            report = dict(repeats=args.repeat, init_ms=init_ms, results={})
            if not args.matrix_only:
                report["count"] = args.count
                report["results"].update(benchmark(cpu, gpu, args.count, args.repeat))
                report["edge_counts"] = [1, 63, 64, 65, 255, 256, 257, 4099]
                for n in report["edge_counts"]:
                    benchmark(cpu, gpu, n, 1)
            if not args.elementwise_only:
                n = report["matrix_size"] = args.matrix_size
                report["results"].update(matrix(cpu, gpu, n, n, n, args.repeat))
                report["edge_matrices"] = [(1, 1, 1), (3, 5, 7), (17, 31, 33), (65, 64, 63)]
                for dims in report["edge_matrices"]:
                    matrix(cpu, gpu, *dims, 1)
            report["options"] = {k: v for k, v in os.environ.items() if k in {
                "TESS_GPU", "TESS_GPU_PROFILE", "TESS_GPU_UNROLL", "TESS_GPU_LOCAL", "TESS_GPU_VENDOR",
                "TESS_GPU_TILE"
            }}
            print(json.dumps(report, indent=2))
        finally:
            if os.name == "nt":
                import _ctypes
                _ctypes.FreeLibrary(cpu._handle)


if __name__ == "__main__":
    main()
