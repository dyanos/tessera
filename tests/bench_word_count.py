import argparse
import json
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory
from time import perf_counter_ns

from bench_compiler import ROOT, digest, peak_working_set, wait_unix


RUNTIME = {"win32": "System.Native.dll", "darwin": "libSystem.Native.dylib"}.get(sys.platform, "libSystem.Native.so")


def build(compiler, folder):
    folder.mkdir()
    runtime = (compiler.parent / RUNTIME).resolve(strict=True)
    if os.name == "nt":
        (compiler.parent / "System.Native.lib").resolve(strict=True)
    executable = folder / ("parallel_wc.exe" if os.name == "nt" else "parallel_wc")
    env = os.environ.copy()
    search = {"win32": "PATH", "darwin": "DYLD_LIBRARY_PATH"}.get(sys.platform, "LD_LIBRARY_PATH")
    env[search] = os.pathsep.join([str(folder), str(compiler.parent), env.get(search, "")])
    subprocess.run([compiler, "-O3", "--emit-exe", "--link-path", compiler.parent,
                    "parallel_wc.csec", "-o", executable], cwd=folder.parent, env=env,
                   stdout=subprocess.DEVNULL, check=True, timeout=120)
    local = folder / RUNTIME
    if not local.exists():
        shutil.copy2(runtime, local)
    if digest(local) != digest(runtime):
        raise RuntimeError(f"Unexpected runtime copied to {local}")
    return executable, env


def measure(executable, env, args, expected):
    command = [executable, "../data.txt", str(args.threads), str(args.chunk_bytes)]
    start = perf_counter_ns()
    with subprocess.Popen(command, cwd=executable.parent, env=env, stdout=subprocess.PIPE) as process:
        try:
            if os.name == "nt":
                process.wait(timeout=120)
                peak = peak_working_set(process)
            else:
                peak = wait_unix(process)
        except subprocess.TimeoutExpired:
            process.kill()
            raise
        elapsed = (perf_counter_ns() - start) / 1e9
        output = process.stdout.read().strip()
        if process.returncode or output != f"{expected} ../data.txt".encode():
            raise RuntimeError(f"{executable}: exit {process.returncode}, expected {expected} lines, got {output!r}")
    return elapsed, peak


def benchmark(args, folder):
    shutil.copy2(ROOT / "examples/parallel_wc.csec", folder)
    shutil.copytree(ROOT / "lib", folder / "lib")
    data = folder / "data.txt"
    size = args.size_mib << 20
    subprocess.run([sys.executable, ROOT / "examples/parallel_wc_bench/gen.py", data, str(size)],
                   cwd=folder, check=True, stdout=subprocess.DEVNULL)
    if data.stat().st_size != size:
        raise RuntimeError("Generated input size mismatch")
    with data.open("rb") as stream:
        lines = sum(block.count(b"\n") for block in iter(lambda: stream.read(1 << 20), b""))
    report = {"platform": platform.platform(), "cpu": platform.processor(), "optimization": "-O3",
              "threads": args.threads, "chunk_bytes": args.chunk_bytes, "bytes": size, "lines": lines,
              "warmups": 1, "variants": {}}
    jobs = {}
    for name, path in (("baseline", args.baseline), ("candidate", args.compare)):
        compiler = path.resolve(strict=True)
        jobs[name] = build(compiler, folder / name)
        report["variants"][name] = {"compiler": str(compiler), "compiler_sha256": digest(compiler),
                                    "runtime_sha256": digest(folder / name / RUNTIME),
                                    "seconds": [], "peak_rss_bytes": []}
    for i in range(args.repeats + 1):
        for name in (jobs if i % 2 == 0 else reversed(jobs)):
            elapsed, peak = measure(*jobs[name], args, lines)
            if i:
                report["variants"][name]["seconds"].append(elapsed)
                report["variants"][name]["peak_rss_bytes"].append(peak)
    for stats in report["variants"].values():
        stats["median_seconds"] = median(stats["seconds"])
        stats["median_gib_per_second"] = size / (1 << 30) / stats["median_seconds"]
        stats["median_peak_rss_bytes"] = median(stats["peak_rss_bytes"])
    before, after = report["variants"].values()
    report["speedup"] = before["median_seconds"] / after["median_seconds"]
    return report


def main():
    parser = argparse.ArgumentParser(description="Compare parallel_wc on the same warm input, including process startup.")
    parser.add_argument("baseline", type=Path)
    parser.add_argument("--compare", type=Path, required=True)
    parser.add_argument("--size-mib", type=int, default=128)
    parser.add_argument("--threads", type=int, default=4)
    parser.add_argument("--chunk-bytes", type=int, default=0, help="0 uses memory mapping")
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if min(args.size_mib, args.threads, args.repeats) < 1 or not 0 <= args.chunk_bytes <= 2147483647:
        parser.error("Use positive sizes, threads and repeats and a non-negative Int chunk size")
    with TemporaryDirectory() as temp:
        result = json.dumps(benchmark(args, Path(temp)), indent=2)
    if args.output:
        args.output.write_text(result + "\n", encoding="utf-8")
    else:
        print(result)


if __name__ == "__main__":
    main()
