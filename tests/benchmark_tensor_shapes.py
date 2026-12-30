import argparse
import json
import os
import platform
import re
import subprocess
import sys
from collections import Counter
from math import ceil
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory, TemporaryFile
from time import perf_counter_ns

from bench_support import ROOT, digest, peak_working_set, wait_unix


LEVELS = {
    "magnitude": (2, 1024, 1000000),
    "axes": (1, 4, 8),
    "scalar_axes": (1, 4, 8),
    "constraints": (1, 4, 16),
    "depth": (1, 4, 8),
    "branches": (1, 4, 8),
    "reshape": (6,),
}
METRICS = ("type_us", "verify_us", "solver_us", "queries", "unknown", "timeouts", "simplified")


def fixture(family, level, valid):
    helpers = ""
    params = "a: &Tensor<Float, :_m>, x: Long"
    result = "Long"
    requires = "requires extent(a, 0) == x"
    ensures = "ensures result == extent(a, 0)"
    body = "return x;" if valid else "return 0;"
    if family == "magnitude":
        params = f"a: &Tensor<Float, {level}, 2>, x: Long"
    elif family in ("axes", "scalar_axes"):
        rank = max(LEVELS["axes"])
        bounds = []
        if family == "axes":
            axes = ", ".join(f":_d{i}" if i < level else "2" for i in range(rank))
            params = f"a: &Tensor<Float, {axes}>, x: Long"
            terms = [f"extent(a, {i})" for i in range(rank)]
        else:
            terms = [f"d{i}" if i < level else "2" for i in range(rank)]
            params = ", ".join(f"{d}: Long" for d in terms[:level] + ["x"])
            limit = (1 << 59) // (2 ** (rank - level) if level == 1 else 1)
            bounds = [f"requires 0 <= {d} and {d} <= {limit}" for d in terms[:level]]
        requires = "\n".join(bounds + [f"requires {term} <= x" for term in terms])
        ensures = "\n".join(f"ensures result >= {term}" for term in terms)
        body = "return x;"
        if not valid:
            ensures = ensures.replace(">=", "<", 1)
    elif family == "constraints":
        params = "a: &Tensor<Float, :_m>, " + ", ".join(f"x{i}: Long" for i in range(max(LEVELS[family])))
        requires = "requires x0 >= extent(a, 0)" + "".join(
            f"\nrequires x{i} >= x{i - 1}" for i in range(1, level))
        ensures = "ensures result >= extent(a, 0)"
        body = f"return x{level - 1};" if valid else "return 0;"
    elif family == "depth":
        body = "return x;"
        for i in range(level):
            helpers += f"def relay{i}({params}): Long\n{requires}\n{ensures}\n{{ {body} }}\n"
            body = f"return relay{i}(&a, x);"
        if not valid:
            ensures = "ensures result != extent(a, 0)"
    elif family == "branches":
        params += ", selector: Int"
        body = "".join(f"if (selector == {i}) {{ return x; }}\n" for i in range(level)) + body
    elif family == "reshape":
        params = "a: &Tensor<Double, :_m, :_n>"
        result = "Tensor<Double, 3, 2>"
        requires = f"requires extent(a, 0) * extent(a, 1) == {level}"
        ensures = f"ensures extent(result, 0) == {3 if valid else 2}"
        body = "return reshape(a, 3, 2);"
    else:
        raise ValueError(family)
    return (helpers + f"def probe({params}): {result}\n{requires}\n{ensures}\n{{\n{body}\n}}\n"
            "def main(): Int { return 0; }\n")


def verdict(code, text, stats):
    if "Type checking found" in text or "Type error:" in text:
        return "type_error"
    if stats.get("unknown", 0) or "could not decide" in text:
        return "solver_timeout" if "time limit" in text or stats.get("timeouts", 0) else "inconclusive"
    if "shape: inconclusive" in text:
        return "inconclusive"
    if any(key not in stats for key in (*METRICS, "timeout_ms", "z3")):
        return "missing_stats"
    verified = re.search(r"^verified: probe \([1-9]\d* checks?\)", text, re.M)
    if code == 0 and verified and "0 error(s), 0 warning(s)" in text:
        return "proved"
    if (code == 1 and not verified and "'probe' may return without satisfying" in text
            and "counterexample:" in text and "1 error(s), 0 warning(s)" in text):
        return "counterexample"
    return "unexpected_diagnostic"


def measure(command, expected, timeout_ms):
    with TemporaryFile() as output:
        start = perf_counter_ns()
        with subprocess.Popen(command, cwd=ROOT, stdout=output, stderr=subprocess.STDOUT) as process:
            timed_out = False
            try:
                if os.name == "nt":
                    process.wait(timeout=120)
                else:
                    peak = wait_unix(process)
            except subprocess.TimeoutExpired:
                timed_out = True
                process.kill()
                process.wait()
                peak = None
            elapsed = (perf_counter_ns() - start) // 1000
            if os.name == "nt":
                peak = peak_working_set(process)
        output.seek(0)
        text = output.read().decode("utf-8", errors="replace").replace("\r", "")
    lines = re.findall(r"^verify-stats: (.+)$", text, re.M)
    stats = {}
    if len(lines) == 1:
        for key, value in re.findall(r"(\w+)=(\S+)", lines[0]):
            if key == "z3":
                stats[key] = value
            elif value.isdecimal():
                stats[key] = int(value)
    status = "process_timeout" if timed_out else verdict(process.returncode, text, stats)
    if stats.get("timeout_ms", timeout_ms) != timeout_ms:
        status = "wrong_timeout_setting"
    if status == "proved" and expected == "counterexample":
        status = "wrong_proof"
    sample = dict(stats, status=status, process_us=elapsed, peak_rss_bytes=peak, exit_code=process.returncode)
    if status != expected:
        sample["diagnostic"] = text[-4000:]
    return sample


def summarize(samples):
    counts = Counter(sample["status"] for sample in samples)
    result = {"outcomes": counts, "timeout_rate": (counts["process_timeout"] + counts["solver_timeout"]) / len(samples)}
    for name in (*METRICS, "process_us", "peak_rss_bytes"):
        values = sorted(sample[name] for sample in samples if sample.get(name) is not None)
        if values:
            result[name] = {"n": len(values), "median": median(values), "p95": values[ceil(0.95 * len(values)) - 1]}
            if name == "peak_rss_bytes":
                result[name]["max"] = max(values)
    return result


def run(args, folder):
    compiler = args.compiler.resolve(strict=True)
    flags = ["--verify", "--verify-stats", "--verify-timeout", str(args.timeout_ms)]
    report = {
        "platform": platform.platform(), "cpu": platform.processor(), "logical_cpus": os.cpu_count(),
        "compiler": str(compiler), "compiler_sha256": digest(compiler), "build": args.build_label,
        "warmups": args.warmups, "repeats": args.repeats, "process_timeout_seconds": 120,
        "flags": flags, "cases": [], "failures": 0,
    }
    for library in ("System.Compiler.dll", "libSystem.Compiler.dylib", "libSystem.Compiler.so"):
        binary = compiler.with_name(library)
        if binary.is_file():
            report["compiler_library_sha256"] = digest(binary)
            break
    jobs = []
    for family, levels in LEVELS.items():
        if args.family and family not in args.family:
            continue
        extra = ["--experimental-verify-shapes"] if family == "reshape" else []
        for level in levels:
            for valid in (True, False):
                expected = "proved" if valid else "counterexample"
                path = folder / f"{family}_{level}_{expected}.csec"
                path.write_text(fixture(family, level, valid), encoding="utf-8")
                case = {"family": family, "level": level, "expected": expected, "extra_flags": extra, "samples": []}
                report["cases"].append(case)
                jobs.append(([compiler, *flags, *extra, path], case))
    for index in range(args.warmups + args.repeats):
        for command, case in jobs if index % 2 == 0 else reversed(jobs):
            sample = measure(command, case["expected"], args.timeout_ms)
            if sample["status"] != case["expected"]:
                report["failures"] += 1
                if index < args.warmups:
                    case.setdefault("warmup_failures", []).append(sample)
            if index >= args.warmups:
                case["samples"].append(sample)
    for case in report["cases"]:
        case["summary"] = summarize(case["samples"])
    return report


def main():
    parser = argparse.ArgumentParser(description="Benchmark paired Tessera shape proofs and counterexamples.")
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--build-label", help="Build configuration or version in addition to the binary hash")
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--warmups", type=int, default=1)
    parser.add_argument("--timeout-ms", type=int, default=10000)
    parser.add_argument("--family", action="append", choices=LEVELS)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.warmups < 0 or args.repeats < 1 or args.timeout_ms < 1:
        parser.error("Expected positive repeats and timeout, and nonnegative warmups")
    with TemporaryDirectory() as folder:
        report = run(args, Path(folder))
    data = json.dumps(report, indent=2)
    if args.output:
        args.output.write_text(data + "\n", encoding="utf-8")
    else:
        print(data)
    print(f"{len(report['cases'])} cases, {report['failures']} unexpected runs (including warmups)", file=sys.stderr)
    return int(bool(report["failures"]))


if __name__ == "__main__":
    sys.exit(main())
