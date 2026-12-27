import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def build(native, clang, output, runtime, timeout):
    output.mkdir(parents=True, exist_ok=True)
    source = ROOT / "selfhost/src/compiler.csec"
    env = dict(os.environ, PATH=os.pathsep.join([str(native.parent), str(clang.parent), os.environ["PATH"]]))

    def run(*command, expected=0):
        result = subprocess.run(command, cwd=output, env=env, timeout=timeout)
        if result.returncode != expected:
            raise SystemExit(f"{command} exited {result.returncode}, expected {expected}")

    def emit(compiler, program, ir):
        with tempfile.TemporaryDirectory(dir=output) as temporary:
            fresh = Path(temporary) / ir.name
            run(compiler, program, fresh, "llvm")
            if not fresh.is_file() or not fresh.stat().st_size:
                raise SystemExit(f"{compiler} did not emit {ir.name}")
            fresh.replace(ir)

    previous = None
    for stage in range(1, 5):
        exe = output / f"stage{stage}.exe"
        print(f"Building {exe}", flush=True)
        if previous is None:
            run(native, "--emit-exe", source, "-o", exe)
        else:
            ir = exe.with_suffix(".ll")
            emit(previous, source, ir)
            run(clang, "-Wno-override-module", ir, runtime, "-o", exe)
        probe = output / f"subset{stage}.ll"
        emit(exe, ROOT / "selfhost/llvm_subset.csec", probe)
        run(native, "--run-ir", probe, expected=10)
        print(f"Stage {stage} subset passed", flush=True)
        previous = exe
    if any((output / "subset2.ll").read_bytes() != (output / f"subset{i}.ll").read_bytes() for i in (3, 4)):
        raise SystemExit("Stages 2 through 4 generated different subset IR")
    if (output / "stage2.ll").read_bytes() != (output / "stage3.ll").read_bytes():
        print("Stage 1 and 2 compiler IR outputs differ", flush=True)
    check = output / "stage4-recompile.ll"
    emit(previous, source, check)
    if not (check.read_bytes() == (output / "stage4.ll").read_bytes() == (output / "stage3.ll").read_bytes()):
        raise SystemExit("Stages 2 through 4 generated different compiler IR")
    print("Stages 2 through 4 generated identical compiler and subset IR")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("--output", type=Path, default=ROOT / ".worklog/stages")
    parser.add_argument("--clang", type=Path, default=shutil.which("clang") or "C:/Program Files/LLVM/bin/clang.exe")
    parser.add_argument("--runtime", type=Path)
    parser.add_argument("--timeout", type=int, default=900)
    args = parser.parse_args()
    runtime = args.runtime or args.native.parent / "System.Native.lib"
    build(args.native.resolve(strict=True), args.clang.resolve(strict=True), args.output.resolve(),
          runtime.resolve(strict=True), args.timeout)
