import argparse
import filecmp
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def check_nested_driver(compiler, output, env, timeout):
    source = (ROOT / "selfhost/csec_compiler.csec").read_text(encoding="utf8")
    branch = 'if (tess_pass_is("macro-module")) {'
    if source.count(branch) != 1:
        raise SystemExit("Missing macro pass selection in the assembled driver")
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        folder = Path(tmp)
        driver = folder / "driver.csec"
        marker = folder / "driver-used.txt"
        driver.write_text(source.replace(branch, branch + '\n        System.IO.File.WriteAllText("driver-used.txt", "yes");'),
                          encoding="utf8")
        ir = folder / "driver.ll"
        fixture = ROOT / "tests/macros/positive/p2_proc.t"
        subprocess.run([compiler, "--emit-ir", driver, "-o", ir], cwd=folder, env=env, check=True, timeout=timeout)
        for mode, program in [("--run-ir", ir), ("--run", driver)]:
            child_env = dict(env, CSEC_CACHE=str(folder / ("cache % \uce90\uc2dc" + mode)))
            marker.unlink(missing_ok=True)
            generated = folder / f"fixture{mode}.ll"
            subprocess.run([compiler, mode, program, "--", fixture, generated, "llvm"], cwd=folder, env=child_env,
                           check=True, stdin=subprocess.DEVNULL, timeout=timeout)
            if not marker.is_file() or marker.read_text(encoding="utf8") != "yes":
                raise SystemExit(f"{mode} bypassed the Tessera driver when compiling a macro module")
            subprocess.run([compiler, "--run-ir", generated], cwd=folder, env=child_env, check=True, timeout=timeout)
    print("Nested IR and source drivers compiled their own procedural macros")


def build(native, clang, output, runtime, timeout):
    output.mkdir(parents=True, exist_ok=True)
    source = ROOT / "selfhost/src/compiler.csec"
    if ROOT not in (output, output.parent, output.parent.parent):
        shutil.copytree(ROOT / "lib/std", output / "lib/std", dirs_exist_ok=True)
    paths = [p for p in os.environ["PATH"].split(os.pathsep) if p and Path(p).resolve() != native.parent]
    if clang:
        paths.insert(0, str(clang.parent))
    env = dict(os.environ, PATH=os.pathsep.join(paths), CSEC_LIB_PATH=str(ROOT / "lib"),
               CSEC_CACHE=str(output / ".tess-cache"))
    passes = runtime.with_name(runtime.name.replace("System.Native", "System.Compiler"))
    if not passes.is_file() or passes == runtime:
        raise SystemExit(f"Missing compiler pass library beside {runtime}")
    dependencies = [runtime, passes]
    if os.name == "nt":
        dependencies.extend([runtime.with_suffix(".dll"), passes.with_suffix(".dll"), passes.with_suffix(".res")])

    def run(*command, expected=0):
        result = subprocess.run(command, cwd=output, env=env, timeout=timeout, stdin=subprocess.DEVNULL)
        if result.returncode != expected:
            raise SystemExit(f"{command} exited {result.returncode}, expected {expected}")

    def emit(compiler, program, ir):
        with tempfile.TemporaryDirectory(dir=output) as temporary:
            fresh = Path(temporary) / ir.name
            run(compiler, program, fresh, "llvm")
            if not fresh.is_file() or not fresh.stat().st_size:
                raise SystemExit(f"{compiler} did not emit {ir.name}")
            if program == source:
                text = fresh.read_bytes()
                required = [b"@tess_pass_" + phase + b"(" for phase in
                            (b"lex", b"parse", b"types", b"codegen", b"check_ir", b"write_ir")]
                if not all(b"call i32 " + name in text for name in required):
                    raise SystemExit(f"{compiler} did not emit the Tessera phase calls")
                if b"@tess_compile(" in text or b"tessCompilerMain" in text:
                    raise SystemExit(f"{compiler} emitted a native driver call")
            fresh.replace(ir)

    previous = native
    for stage in range(1, 5):
        exe = output / (f"stage{stage}.exe" if os.name == "nt" else f"stage{stage}")
        print(f"Building {exe}", flush=True)
        if stage > 1:
            ir = exe.with_suffix(".ll")
            emit(previous, source, ir)
        with tempfile.NamedTemporaryFile(dir=output, suffix=exe.suffix) as placeholder:
            fresh = Path(placeholder.name)
        try:
            if stage > 1 and clang:
                if os.name == "nt":
                    link_flags = ["-Xlinker", passes.with_suffix(".res")]
                else:
                    origin = "@executable_path" if sys.platform == "darwin" else "$ORIGIN"
                    link_flags = [f"-Wl,-rpath,{origin}"]
                run(clang, "-Wno-override-module", ir, runtime, passes, *link_flags, "-o", fresh)
            else:
                paths = ["--link-path", runtime.parent] if stage == 1 and runtime.parent != native.parent else []
                run(previous, "--emit-exe", source, "-o", fresh, *paths)
            if stage == 1:
                for library in dependencies:
                    copied = output / library.name
                    if not copied.is_file() or not filecmp.cmp(library, copied, shallow=False):
                        raise SystemExit(f"Missing or stale bootstrap dependency: {copied}")
            if not fresh.is_file() or not fresh.stat().st_size:
                raise SystemExit(f"{previous} did not emit {exe.name}")
            fresh.replace(exe)
        finally:
            fresh.unlink(missing_ok=True)
        probe = output / f"subset{stage}.ll"
        emit(exe, ROOT / "selfhost/llvm_subset.csec", probe)
        run(exe, "--run-ir", probe, expected=10)
        print(f"Stage {stage} subset passed", flush=True)
        previous = exe
    if any((output / "subset1.ll").read_bytes() != (output / f"subset{i}.ll").read_bytes() for i in (2, 3, 4)):
        raise SystemExit("Stages 1 through 4 generated different subset IR")
    check = output / "stage4-recompile.ll"
    emit(previous, source, check)
    if any(check.read_bytes() != (output / f"stage{i}.ll").read_bytes() for i in (2, 3, 4)):
        raise SystemExit("Stages 1 through 4 generated different compiler IR")
    print("Stages 1 through 4 generated identical compiler and subset IR")
    check_nested_driver(previous, output, env, timeout)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("--output", type=Path, default=ROOT / ".worklog/stages")
    parser.add_argument("--clang", type=Path, help="link emitted IR with this Clang instead of the previous stage")
    parser.add_argument("--runtime", type=Path)
    parser.add_argument("--timeout", type=int, default=900)
    args = parser.parse_args()
    library = "System.Native.lib" if os.name == "nt" else "libSystem.Native." + ("dylib" if sys.platform == "darwin" else "so")
    runtime = args.runtime or args.native.parent / library
    build(args.native.resolve(strict=True), args.clang and args.clang.resolve(strict=True), args.output.resolve(),
          runtime.resolve(strict=True), args.timeout)
