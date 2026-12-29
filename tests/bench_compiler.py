import argparse
import hashlib
import json
import platform
import subprocess
import sys
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory
from time import perf_counter_ns


ROOT = Path(__file__).resolve().parents[1]
SOURCES = [
    "tests/positive/00_smoke/002_basic_functions.csec",
    "selfhost/src/compiler.csec",
]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def benchmark(compilers, source, output, repeats, profile):
    samples = {name: [] for name in compilers}
    expected = None
    order = list(compilers)
    for round_index in range(repeats + 1):
        for name in order:
            output.unlink(missing_ok=True)
            command = [compilers[name], "--emit-ir", source, "-o", output]
            start = perf_counter_ns()
            subprocess.run(command, cwd=ROOT, check=True, timeout=120, stdout=subprocess.DEVNULL)
            elapsed = (perf_counter_ns() - start) / 1_000_000
            if not output.stat().st_size:
                raise RuntimeError(f"{name}: empty IR for {source}")
            actual = digest(output)
            if expected is None:
                expected = actual
            elif actual != expected:
                raise RuntimeError(f"{name}: IR differs from baseline for {source}, round {round_index}")
            if round_index:
                samples[name].append(elapsed)
        order.reverse()
    result = {
        "ir_sha256": expected,
        "samples_ms": samples,
        "median_ms": {name: median(times) for name, times in samples.items()},
    }

    if profile:
        stages = {}
        report = output.with_suffix(".json")
        for name, compiler in compilers.items():
            output.unlink()
            report.unlink(missing_ok=True)
            subprocess.run([sys.executable, ROOT / "tests/compiler_session.py", compiler, source, output, report],
                           cwd=ROOT, check=True, timeout=120, stdout=subprocess.DEVNULL)
            if digest(output) != expected:
                raise RuntimeError(f"{name}: shared passes differ from CLI for {source}")
            stages[name] = json.loads(report.read_text(encoding="utf-8"))
        result["single_pass_profile_ms"] = stages
    return result


def main():
    parser = argparse.ArgumentParser(description="Measure fresh-process --emit-ir time with one warmup.")
    parser.add_argument("baseline", type=Path)
    parser.add_argument("--compare", type=Path)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--profile", action="store_true", help="also time each System.Compiler pass once")
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error("--repeats must be positive")
    compilers = {"baseline": args.baseline.resolve(strict=True)}
    if args.compare:
        compilers["candidate"] = args.compare.resolve(strict=True)
    report = {
        "platform": platform.platform(),
        "cpu": platform.processor(),
        "python": platform.python_version(),
        "compilers": {k: {"path": str(v), "sha256": digest(v)} for k, v in compilers.items()},
        "command": ["--emit-ir", "<source>", "-o", "<output>"],
        "warmups": 1,
    }
    with TemporaryDirectory() as directory:
        output = Path(directory) / "bench.ll"
        report["cases"] = {s: benchmark(compilers, s, output, args.repeats, args.profile) for s in SOURCES}
    result = json.dumps(report, indent=2)
    if args.output:
        args.output.write_text(result + "\n", encoding="utf-8")
    else:
        print(result)


if __name__ == "__main__":
    main()
