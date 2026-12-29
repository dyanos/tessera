import argparse
import hashlib
import json
import os
import platform
import signal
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


def peak_working_set(process):
    import ctypes

    class Counters(ctypes.Structure):
        _fields_ = [("size", ctypes.c_uint32), ("faults", ctypes.c_uint32),
                    ("peak", ctypes.c_size_t), ("remaining", ctypes.c_size_t * 7)]

    counters = Counters()
    query = ctypes.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
    query.argtypes = [ctypes.c_void_p, ctypes.POINTER(Counters), ctypes.c_uint32]
    if not query(int(process._handle), ctypes.byref(counters), ctypes.sizeof(counters)):
        raise ctypes.WinError(ctypes.get_last_error())
    return counters.peak


def wait_unix(process):
    def timeout(*_):
        raise subprocess.TimeoutExpired(process.args, 120)

    previous = signal.signal(signal.SIGALRM, timeout)
    signal.alarm(120)
    try:
        _, status, usage = os.wait4(process.pid, 0)
        process.returncode = os.waitstatus_to_exitcode(status)
        return usage.ru_maxrss * (1 if sys.platform == "darwin" else 1024)
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, previous)


def measure(command, env, rss):
    start = perf_counter_ns()
    with subprocess.Popen(command, cwd=ROOT, env=env, stdout=subprocess.DEVNULL) as process:
        try:
            if os.name == "nt":
                process.wait(timeout=120)
                peak = None
            else:
                peak = wait_unix(process)
        except subprocess.TimeoutExpired:
            process.kill()
            raise
        elapsed = (perf_counter_ns() - start) / 1_000_000
        if process.returncode:
            raise subprocess.CalledProcessError(process.returncode, command)
        if rss and os.name == "nt":
            peak = peak_working_set(process)
    return elapsed, peak


def benchmark(compilers, source, output, args, cache=None):
    samples = {name: [] for name in compilers}
    peaks = {name: [] for name in compilers}
    expected = None
    order = list(compilers)
    for round_index in range(args.repeats + 1):
        for name in order:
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
        order.reverse()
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
    for enabled, label, extra in [
        (args.profile, "single_pass_profile_ms", []),
        (args.batch, "batch", [str(args.repeats)]),
    ]:
        if not enabled:
            continue
        stages = {}
        report = output.with_suffix(".json")
        for name, compiler in compilers.items():
            output.unlink()
            report.unlink(missing_ok=True)
            subprocess.run([sys.executable, ROOT / "tests/compiler_session.py", compiler, source, output, report, *extra],
                           cwd=ROOT, check=True, timeout=120 * (args.repeats + 1) if extra else 120,
                           stdout=subprocess.DEVNULL)
            if digest(output) != expected:
                raise RuntimeError(f"{name}: shared passes differ from CLI for {source}")
            stages[name] = json.loads(report.read_text(encoding="utf-8"))
        result[label] = stages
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
            profiles = {}
            for name, compiler in compilers.items():
                folder = output.parent / ("link-" + name)
                folder.mkdir()
                program = folder / ("example.exe" if os.name == "nt" else "example")
                stages = folder / "stages.json"
                subprocess.run([sys.executable, ROOT / "tests/compiler_session.py", compiler, SOURCES[0],
                                program, stages, "--link"], cwd=ROOT, check=True, timeout=180,
                               stdout=subprocess.DEVNULL)
                run = subprocess.run([program], cwd=folder, timeout=30, capture_output=True)
                if run.returncode != 22:
                    raise RuntimeError(f"{name}: linked program returned {run.returncode} instead of 22")
                profiles[name] = json.loads(stages.read_text(encoding="utf-8"))
            report["link_profile_ms"] = profiles
    result = json.dumps(report, indent=2)
    if args.output:
        args.output.write_text(result + "\n", encoding="utf-8")
    else:
        print(result)


if __name__ == "__main__":
    main()
