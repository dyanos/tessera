import argparse
import json
import os
import re
import shutil
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory, TemporaryFile

from bench_support import alternating_runs, checked_runtime, digest, measure, runtime_environment


def sample(executable, env):
    with TemporaryFile() as output:
        elapsed, peak = measure([executable], env, True, cwd=executable.parent, stdout=output)
        output.seek(0)
        text = output.read().decode("utf-8")
    fields = {key: int(value) for key, value in re.findall(r"(\w+_ms|checksum)=(\d+)", text)}
    if "semantic_check=passed" not in text or not {"replace_ms", "checksum"} <= fields.keys():
        raise ValueError(f"Missing string benchmark checks in {text!r}")
    return dict(fields, process_ms=elapsed, peak_rss_bytes=peak)


def benchmark(compilers, program, repeats, root):
    results = {}
    jobs = []
    for name, compiler in compilers.items():
        folder = root / name
        folder.mkdir()
        executable = shutil.copy2(program, folder)
        env = runtime_environment(compiler, folder)
        results[name] = {"runtime_sha256": checked_runtime(compiler, folder), "samples": []}
        jobs.append((name, Path(executable), env))
    checksum = None
    for index, (name, executable, env) in alternating_runs(jobs, repeats):
        row = sample(executable, env)
        if checksum is None:
            checksum = row["checksum"]
        if row["checksum"] != checksum:
            raise ValueError(f"String result changed for {name} in round {index}")
        if index:
            results[name]["samples"].append(row)
    return results


def main():
    parser = argparse.ArgumentParser(description="Run one string benchmark against each compiler's System.Native.")
    parser.add_argument("baseline", type=Path)
    parser.add_argument("--compare", type=Path)
    parser.add_argument("--benchmark", type=Path)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error("--repeats must be positive")
    compilers = {"baseline": args.baseline.resolve(strict=True)}
    if args.compare:
        compilers["candidate"] = args.compare.resolve(strict=True)
    filename = "tess-runtime-tests.exe" if os.name == "nt" else "tess-runtime-tests"
    program = (args.benchmark or (args.compare or args.baseline).with_name(filename)).resolve(strict=True)
    with TemporaryDirectory() as tmp:
        variants = benchmark(compilers, program, args.repeats, Path(tmp))
    for name, variant in variants.items():
        print(name)
        rows = variant["samples"]
        for key in rows[0]:
            values = [row[key] for row in rows]
            print(key, median(values), min(values), max(values))
    if args.output:
        report = {"benchmark_sha256": digest(program), "warmups": 1, "variants": variants}
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
