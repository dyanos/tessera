"""Whole-program native timings including launch, allocations and result checks.

The Windows AOT toolchain rejects LLVM target_mem emitted for optimized sorting,
so that case uses -O0. Each build includes compiler startup and linking.
"""

import ast
from pathlib import Path
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import perf_counter_ns


def fixture(file, name):
    tree = ast.parse(Path(__file__).with_name(file).read_text(encoding="utf-8"))
    return next(ast.literal_eval(stmt.value) for stmt in tree.body
                if isinstance(stmt, ast.Assign) and isinstance(stmt.targets[0], ast.Name)
                and stmt.targets[0].id == name)


def cases():
    sig = fixture("dispatch.py", "sig")
    matrix = ("[@Dispatch] def matmul" + sig
              + "[@Specialize(matmul, 100, _m == 16 and _k == 16 and _n == 16)] def exact16" + sig
              + """
def main(): Int {
    val a = new Tensor<Float, 16, 16>(1.0);
    val b = new Tensor<Float, 16, 16>(2.0);
    val c = matmul(&a, &b);
    if (c[15, 15] != 32.0) { return 1; }
    return 0;
}
""")
    yield "matmul16", 12000, matrix, [], matrix.replace("matmul(&a", "exact16(&a")
    experimental = ["--experimental-dispatch"]
    attention = fixture("dispatch_domains.py", "attention")
    attention = attention.replace("< 0.000000000001", "* 1000000000000.0 < 1.0")
    yield "attention", 5000, attention, experimental, attention.replace("self_attention(&x, true)", "causal64(&x, true)")
    sorting = fixture("dispatch_domains.py", "sorting")
    direct = sorting.replace("sort_keys(3, 9", "insertion(3, 9").replace(
        "sort_keys(4, 2, 1, 0, 2, 12)", "counting(4, 2, 1, 0, 2, 12)")
    yield "sorting", 50000, sorting, experimental, direct
    guard = """
[@Dispatch] def value(n: Int): Int = n
[@Specialize(value, 1)] def zero(n: Int): Int requires n == 0 { return 0; }
def relay(n: Int): Int = value(n)
def main(): Int {
    var i = 0;
    while (i < 10000000) {
        if (relay(i % 2) != i % 2) { return 1; }
        i = i + 1;
    }
    return 0;
}
"""
    manual = guard.replace("= value(n)", "{ if (n == 0) { return zero(n); } return value(n); }")
    yield "guard", 10000000, guard, ["--experimental-runtime-dispatch"], manual


def repeat(source, count):
    return source.replace("def main()", "def work()") + f"""
def main(): Int {{
    var i = 0;
    while (i < {count}) {{
        val status = work();
        if (status != 0) {{ return status; }}
        i = i + 1;
    }}
    return 0;
}}
"""


def timed(command):
    start = perf_counter_ns()
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    elapsed = (perf_counter_ns() - start) / 1_000_000
    if result.returncode:
        raise RuntimeError((command, result.returncode, result.stdout.decode(errors="replace")))
    return elapsed


def benchmark(compiler, folder, name, count, source, flags, direct):
    jobs = []
    optimization = "-O0" if name in ("sorting", "guard") else "-O2"
    disabled = ["--no-dispatch"]
    for mode, text, options in [("general", source, disabled), ("selected", source, flags), ("direct", direct, disabled)]:
        path = folder / f"{name}_{mode}.t"
        path.write_text(text if name == "guard" else repeat(text, count), encoding="utf-8")
        exe = path.with_suffix(".exe")
        command = [compiler, optimization, "--emit-exe", *options, path, "-o", exe]
        jobs.append((mode, command, exe, [], []))
    for _ in range(5):
        for _, command, exe, builds, _ in jobs:
            exe.unlink(missing_ok=True)
            builds.append(timed(command))
    for _, _, exe, _, _ in jobs:
        timed([exe])
    for _ in range(7):
        for _, _, exe, _, runs in jobs:
            runs.append(timed([exe]))
    for mode, _, exe, builds, runs in jobs:
        print(name, optimization, count, mode, f"{median(builds):.2f}", f"{median(runs):.2f}",
              f"{min(runs):.2f}", f"{max(runs):.2f}", exe.stat().st_size, flush=True)


if __name__ == "__main__":
    print("case opt iterations mode compile_link_ms_median5 process_ms_median7 min_ms max_ms exe_bytes", flush=True)
    with TemporaryDirectory() as tmp:
        for case in cases():
            benchmark(Path(sys.argv[1]).resolve(), Path(tmp), *case)
