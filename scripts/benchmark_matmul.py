import argparse
import json
import os
import re
import subprocess
import tempfile
from pathlib import Path
from statistics import median


ROOT = Path(__file__).resolve().parents[1]
SHAPES = [(8, 16, 16), (8, 16, 64), (16, 8, 16), (8, 64, 16),
          (32, 32, 32), (64, 64, 64), (128, 128, 128), (256, 256, 256), (512, 512, 512)]


def fixture(m, k, n, repeats, duration):
    return f"""
import std.matmul;
external def clock(): Int;
external def csec_gpu_launches(): Long;

def main(): Int {{
    val a = new Tensor<Double, {m}, {k}>(1.0);
    val b = new Tensor<Double, {k}, {n}>(2.0);
    a[{m-1}, {k-1}] = 3.0;
    b[{k-1}, {n-1}] = 5.0;
    val check = mm(&a, &b);
    var row = 0;
    while (row < {m}) {{
        var col = 0;
        while (col < {n}) {{
            var left = 1.0;
            var right = 2.0;
            if (row == {m-1}) {{ left = 3.0; }}
            if (col == {n-1}) {{ right = 5.0; }}
            if (check[row, col] != {2*k-2}.0 + left * right) {{ return 1; }}
            col = col + 1;
        }}
        row = row + 1;
    }}
    var rounds = 1;
    var samples = 0;
    while (samples < {repeats}) {{
        val before = csec_gpu_launches();
        val start = clock();
        var i = 0;
        while (i < rounds) {{
            val out = mm(&a, &b);
            if (out[{m-1}, {n-1}] != {2*k+13}.0) {{ return 2; }}
            i = i + 1;
        }}
        val elapsed = clock() - start;
        if (samples == 0 and elapsed < {duration} and rounds < 16777216) {{
            rounds = rounds * 2;
        }} else {{
            println(rounds);
            println(elapsed);
            println(csec_gpu_launches() - before);
            samples = samples + 1;
        }}
    }}
    return 0;
}}
"""


def run(args, path, target):
    flags = []
    if target == "general":
        flags.append("--no-dispatch")
    elif args.experimental_dispatch:
        flags.append("--experimental-dispatch")
    env = dict(os.environ, TESS_GPU="auto", TESS_GPU_VENDOR=args.device,
               TESS_GPU_TRACE="0", TESS_GPU_PROFILE="0")
    process = subprocess.run([args.compiler.resolve(), "--run", "-O2", "--trace-dispatch", *flags, path],
                             cwd=ROOT, capture_output=True, text=True, errors="replace", env=env, timeout=120)
    trace = re.findall(r"dispatch line \d+ mm -> (\w+)", process.stderr)
    if process.returncode or trace != [target, target]:
        raise RuntimeError(f"{path.stem} {flags}, exit {process.returncode}\n{process.stdout}\n{process.stderr}")
    data = [int(x) for x in process.stdout.splitlines() if x.isdecimal()]
    if len(data) != 3 * args.repeat:
        raise RuntimeError(process.stdout)
    rows = list(zip(data[::3], data[1::3], data[2::3]))
    launches = {gpu / rounds for rounds, ms, gpu in rows}
    if launches not in ({0}, {1}):
        raise RuntimeError(f"Mixed CPU/GPU dispatch: {rows}")
    timings = [ms * 1000 / rounds for rounds, ms, gpu in rows]
    return dict(target=trace[0], backend="gpu" if launches == {1} else "cpu",
                rounds=rows[0][0], median_us=median(timings), samples_us=timings)


def main():
    parser = argparse.ArgumentParser(description="Windows MSVC wall-clock timings for std.matmul")
    parser.add_argument("--compiler", type=Path, default=ROOT / "x64/Release/tess.exe")
    parser.add_argument("--repeat", type=int, default=5)
    parser.add_argument("--min-ms", type=int, default=60)
    parser.add_argument("--device", choices=["amd", "nvidia"], default="amd")
    parser.add_argument("--allow-cpu", action="store_true")
    parser.add_argument("--experimental-dispatch", action="store_true")
    args = parser.parse_args()
    if os.name != "nt" or min(args.repeat, args.min_ms) < 1:
        parser.error("requires Windows and positive repeat and min-ms")
    report = {}
    with tempfile.TemporaryDirectory() as folder:
        for index, shape in enumerate(SHAPES):
            name = "x".join(map(str, shape))
            path = Path(folder) / f"mm_{name}.t"
            path.write_text(fixture(*shape, args.repeat, args.min_ms), encoding="ascii")
            modes = [False, True] if index % 2 == 0 else [True, False]
            target = "mmTiledGPU" if shape[0] >= 256 else "mmContiguousCPU"
            if not args.experimental_dispatch:
                target += "ByShape"
            measurements = {selected: run(args, path, target if selected else "general") for selected in modes}
            base, opt = measurements[False], measurements[True]
            if shape[0] >= 256 and not args.allow_cpu and opt["backend"] != "gpu":
                raise RuntimeError(f"{name} did not launch a GPU kernel on {args.device}")
            report[name] = dict(general=base, selected=opt, speedup=base["median_us"] / opt["median_us"])
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
