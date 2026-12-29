import argparse
import json
import os
import platform
import subprocess
import sys
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory

from bench_support import ROOT, alternating_runs, checked_runtime, digest, measure, runtime_environment


SOURCES = [
    "tests/positive/00_smoke/002_basic_functions.csec",
    "selfhost/src/compiler.csec",
]


def benchmark(compilers, source, output, args, cache=None):
    samples = {name: [] for name in compilers}
    peaks = {name: [] for name in compilers}
    expected = None
    for round_index, name in alternating_runs(compilers, args.repeats):
        output.unlink(missing_ok=True)
        command = [compilers[name], "--emit-ir", source, "-o", output]
        env = None
        if cache:
            folder = output.parent / name / (str(round_index) if cache == "cold" else "warm")
            env = dict(os.environ, CSEC_CACHE=str(folder))
            before = {p: p.stat().st_mtime_ns for p in folder.glob("*.ll")}
        elapsed, peak = measure(command, env, args.rss)
        if cache:
            after = {p: p.stat().st_mtime_ns for p in folder.glob("*.ll")}
            if not after or (round_index and cache == "warm" and before != after):
                raise RuntimeError(f"{name}: unexpected macro cache contents for {cache}")
        if not output.stat().st_size:
            raise RuntimeError(f"{name}: empty IR for {source}")
        actual = digest(output)
        if expected is None:
            expected = actual
        elif actual != expected:
            raise RuntimeError(f"{name}: IR differs from baseline for {source}, round {round_index}")
        if round_index:
            samples[name].append(elapsed)
            if args.rss:
                peaks[name].append(peak)
    result = {
        "ir_sha256": expected,
        "samples_ms": samples,
        "median_ms": {name: median(times) for name, times in samples.items()},
    }

    if args.rss:
        result["peak_rss_bytes"] = peaks
        result["median_peak_rss_bytes"] = {name: median(values) for name, values in peaks.items()}
    if cache:
        return result

    def shared_run(name, repeats=None):
        report = output.with_suffix(".json")
        output.unlink()
        report.unlink(missing_ok=True)
        command = [sys.executable, ROOT / "tests/compiler_session.py", compilers[name], source, output, report]
        if repeats is not None:
            command.append(str(repeats))
        subprocess.run(command, cwd=ROOT, check=True, timeout=120 * ((repeats or 0) + 1),
                       stdout=subprocess.DEVNULL)
        if digest(output) != expected:
            raise RuntimeError(f"{name}: shared passes differ from CLI for {source}")
        return json.loads(report.read_text(encoding="utf-8"))

    if args.profile:
        result["single_pass_profile_ms"] = {name: shared_run(name) for name in compilers}
    if args.batch:
        sizes = [args.repeats]
        if len(compilers) > 1 and args.repeats > 1:
            half = args.repeats // 2
            sizes = [args.repeats - half, half]
        batch_samples = {name: [] for name in compilers}
        for index, name in alternating_runs(compilers, len(sizes) - 1):
            batch = shared_run(name, sizes[index])
            batch_samples[name].extend(batch["samples_ms"])
        result["batch"] = {
            name: {"session_sizes": sizes, "samples_ms": times, "median_ms": median(times), "ir_sha256": expected}
            for name, times in batch_samples.items()
        }
    return result


def macro_cases(compilers, output, args):
    source = output.with_suffix(".t")
    source.write_text('import macro "m.t";\ndef main(): Int = answer!(a)', encoding="utf-8")
    (output.parent / "m.t").write_text(
        'import std.macro;\nimport "helper.t";\n[@Macro]\n'
        'def answer(input: TokenStream): TokenStream = tokens().int(helper())', encoding="utf-8")
    (output.parent / "helper.t").write_text('import "inner.t";\ndef helper(): Int = inner()', encoding="utf-8")
    (output.parent / "inner.t").write_text("def inner(): Int = 42", encoding="utf-8")
    cases = {mode: benchmark(compilers, source, output, args, mode) for mode in ("cold", "warm")}
    if cases["cold"]["ir_sha256"] != cases["warm"]["ir_sha256"]:
        raise RuntimeError("macro cache changed emitted IR")
    return cases


def link_profiles(compilers, root, repeats):
    samples = {name: [] for name in compilers}
    for index, name in alternating_runs(compilers, repeats):
        compiler = compilers[name]
        folder = root / ("link-" + name)
        folder.mkdir(exist_ok=True)
        program = folder / ("example.exe" if os.name == "nt" else "example")
        stages = folder / "stages.json"
        program.unlink(missing_ok=True)
        stages.unlink(missing_ok=True)
        subprocess.run([sys.executable, ROOT / "tests/compiler_session.py", compiler, SOURCES[0],
                        program, stages, "--link"], cwd=ROOT, check=True, timeout=180,
                       stdout=subprocess.DEVNULL)
        checked_runtime(compiler, folder)
        run = subprocess.run([program], cwd=folder, timeout=30, capture_output=True,
                             env=runtime_environment(compiler, folder))
        if run.returncode != 22:
            raise RuntimeError(f"{name}: linked program returned {run.returncode} instead of 22")
        if index:
            samples[name].append(json.loads(stages.read_text(encoding="utf-8")))
    return samples


def main():
    parser = argparse.ArgumentParser(description="Measure fresh-process --emit-ir time with one warmup.")
    parser.add_argument("baseline", type=Path)
    parser.add_argument("--compare", type=Path)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--profile", action="store_true", help="also time each System.Compiler pass once")
    parser.add_argument("--batch", action="store_true", help="repeat requests in one System.Compiler process")
    parser.add_argument("--rss", action="store_true", help="record peak memory for each CLI process")
    parser.add_argument("--link-profile", action="store_true", help="time AOT passes and execute the small program")
    parser.add_argument("--macro-cache", action="store_true", help="compare empty and reused macro IR caches")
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
        report["cases"] = {s: benchmark(compilers, s, output, args) for s in SOURCES}
        if args.macro_cache:
            report["macro_cache"] = macro_cases(compilers, output, args)
        if args.link_profile:
            samples = link_profiles(compilers, output.parent, args.repeats)
            report["link_profile_samples_ms"] = samples
            report["link_profile_ms"] = {
                name: {phase: median(row[phase] for row in rows) for phase in rows[0]}
                for name, rows in samples.items()
            }
    result = json.dumps(report, indent=2)
    if args.output:
        args.output.write_text(result + "\n", encoding="utf-8")
    else:
        print(result)


if __name__ == "__main__":
    main()
