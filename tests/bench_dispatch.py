"""Whole-program native timings including launch, allocations and result checks.

The Windows AOT toolchain rejects LLVM target_mem emitted for optimized sorting,
so that case uses -O0. Each build includes compiler startup and linking.
"""

import argparse
import ast
import json
import platform
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory

from bench_support import alternating_runs, checked_runtime, digest, measure, runtime_environment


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


def benchmark(compilers, folder, case, args):
    name, count, source, flags, direct = case
    optimization = "-O0" if name in ("sorting", "guard") else "-O2"
    disabled = ["--no-dispatch"]
    jobs = []
    rows = []
    for mode, text, options in [("general", source, disabled), ("selected", source, flags), ("direct", direct, disabled)]:
        if args.mode and mode not in args.mode:
            continue
        path = folder / f"{name}_{mode}.t"
        path.write_text(text if name == "guard" else repeat(text, count), encoding="utf-8")
        for variant, compiler in compilers.items():
            output = folder / variant
            output.mkdir(exist_ok=True)
            exe = output / path.with_suffix(".exe").name
            command = [compiler, optimization, "--emit-exe", "--link-path", compiler.parent, *options, path, "-o", exe]
            row = {"case": name, "opt": optimization, "iterations": count, "mode": mode, "variant": variant,
                   "compile_ms": [], "process_ms": [], "peak_rss_bytes": []}
            jobs.append((command, exe, runtime_environment(compiler, output), row))
            rows.append(row)

    for i, (command, exe, env, row) in alternating_runs(jobs, args.build_repeats):
        exe.unlink(missing_ok=True)
        elapsed, _ = measure(command, env, False)
        runtime = checked_runtime(compilers[row["variant"]], exe.parent)
        if row.setdefault("runtime_sha256", runtime) != runtime:
            raise RuntimeError(f"Runtime changed between builds of {exe}")
        measure([exe], env, False, cwd=exe.parent)
        if i:
            row["compile_ms"].append(elapsed)
    for _, exe, _, row in jobs:
        row["exe_bytes"] = exe.stat().st_size
    for i, (_, exe, env, row) in alternating_runs(jobs, args.repeats):
        elapsed, peak = measure([exe], env, True, cwd=exe.parent)
        if i:
            row["process_ms"].append(elapsed)
            row["peak_rss_bytes"].append(peak)
    for row in rows:
        builds = row["compile_ms"]
        runs = row["process_ms"]
        identity = [row["variant"]] if args.compare else []
        print(name, optimization, count, row["mode"], *identity, f"{median(builds):.2f}", f"{median(runs):.2f}",
              f"{min(runs):.2f}", f"{max(runs):.2f}", row["exe_bytes"], flush=True)
    return rows


def main():
    parser = argparse.ArgumentParser(description="Compare dispatch compilation and checked execution times.")
    parser.add_argument("baseline", type=Path)
    parser.add_argument("--compare", type=Path)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--build-repeats", type=int, default=5)
    parser.add_argument("--case", choices=[case[0] for case in cases()], action="append")
    parser.add_argument("--mode", choices=["general", "selected", "direct"], action="append")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if min(args.repeats, args.build_repeats) < 1:
        parser.error("Both repeat counts must be positive")
    compilers = {"baseline": args.baseline.resolve(strict=True)}
    if args.compare:
        compilers["candidate"] = args.compare.resolve(strict=True)
    report = {"platform": platform.platform(), "cpu": platform.processor(), "warmups": 1,
              "compiler_sha256": {name: digest(path) for name, path in compilers.items()}, "cases": []}
    variant = " variant" if args.compare else ""
    print(f"case opt iterations mode{variant} compile_link_ms_median{args.build_repeats} "
          f"process_ms_median{args.repeats} min_ms max_ms exe_bytes", flush=True)
    with TemporaryDirectory() as tmp:
        for case in cases():
            if not args.case or case[0] in args.case:
                report["cases"].extend(benchmark(compilers, Path(tmp), case, args))
    if args.output:
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
