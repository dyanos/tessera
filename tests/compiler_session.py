import ctypes
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import perf_counter_ns


def load_driver(compiler):
    name = {"win32": "System.Compiler.dll", "darwin": "libSystem.Compiler.dylib"}.get(
        sys.platform, "libSystem.Compiler.so")
    api = ctypes.CDLL(str(compiler.with_name(name)))
    begin = api.tess_pass_begin
    begin.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_char_p), ctypes.c_bool]
    passes = "imports partials macros lex parse hygiene sugar defaults enums interfaces captures target types codegen entry check_ir optimize write_ir"
    pipeline = [(stage, getattr(api, "tess_pass_" + stage)) for stage in passes.split()]

    def invoke(*args, emit=False, timings=None, link=False, ready=None):
        argv = (ctypes.c_char_p * len(args))(*map(os.fsencode, args))
        result = begin(os.fsencode(compiler), len(args), argv, False)
        if result != -1:
            return result
        try:
            if ready is not None:
                ready.wait()
            if emit:
                selected = pipeline[:-1] + [("link", api.tess_pass_link)] if link else pipeline
                for stage, run in selected:
                    if timings is not None:
                        start = perf_counter_ns()
                    if run():
                        raise RuntimeError(f"{stage} failed for {args}")
                    if timings is not None:
                        timings[stage] = (perf_counter_ns() - start) / 1_000_000
            return 0
        finally:
            api.tess_pass_end(0)

    return invoke


def batch(compiler, source, output, repeats):
    invoke = load_driver(compiler)
    samples = []
    expected = None
    for index in range(repeats + 1):
        output.unlink(missing_ok=True)
        start = perf_counter_ns()
        if invoke("--emit-ir", source, "-o", output, emit=True):
            raise RuntimeError("compiler rejected batch request")
        elapsed = (perf_counter_ns() - start) / 1_000_000
        actual = hashlib.sha256(output.read_bytes()).hexdigest()
        if expected is None:
            expected = actual
        elif expected != actual:
            raise RuntimeError(f"batch IR differs for {source}, round {index}")
        if index:
            samples.append(elapsed)
    return {"samples_ms": samples, "median_ms": median(samples), "ir_sha256": expected}


def check_nested_arguments(compiler, directory):
    bootstrap = Path(__file__).resolve().parents[1] / "selfhost/src/bootstrap.csec"
    passes = bootstrap.read_text(encoding="utf-8").split("def validateDumpSource(", 1)[0]
    outer = directory / "outer.t"
    child = directory / "child.t"
    child.write_text("""def main(): Int {
    if (commandLineArgCount() != 3 || commandLineArg(1) != "one" || commandLineArg(2) != "two") { return 41; }
    return 0;
}
""", encoding="utf-8")
    outer.write_text(passes + """
def invoke(args: Array[String]): Int {
    val status = tess_pass_begin(commandLineArg(0), args.length, &args, false);
    if (status >= 0) { return status; }
    return tess_pass_end(runCompilerPasses());
}
def restored(): Boolean = commandLineArgCount() == 2 and commandLineArg(1) == "parent"
def main(): Int {
    if (!restored()) { return 50; }
    if (invoke(["--run", "child.t", "--", "one", "two"]) != 0) { return 51; }
    if (!restored()) { return 52; }
    if (invoke(["--run-ir", "child.ll", "--", "one", "two"]) != 0) { return 53; }
    if (!restored()) { return 54; }
    return 0;
}
""", encoding="utf-8")
    for source in (child, outer):
        subprocess.run([compiler, "--emit-ir", source.name, "-o", source.with_suffix(".ll").name],
                       cwd=directory, check=True, timeout=60)
    for mode, path in (("--run", outer), ("--run-ir", outer.with_suffix(".ll"))):
        subprocess.run([compiler, mode, path.name, "--", "parent"], cwd=directory, check=True, timeout=60)


def check_concurrent(invoke, root):
    from concurrent.futures import ThreadPoolExecutor
    from threading import Barrier

    requests = []
    for index, flags in enumerate(([], ["-g"])):
        folder = root / str(index)
        library = folder / "lib"
        library.mkdir(parents=True)
        (library / "value.t").write_text(f"def provider(): Int = {index + 11}\n", encoding="utf-8")
        source = folder / "same.t"
        source.write_text("import value;\ndef main(): Int = provider()", encoding="utf-8")
        output = source.with_suffix(".ll")
        args = ("--emit-ir", *flags, "--lib-path", library, source, "-o", output)
        if invoke(*args, emit=True):
            raise AssertionError("isolated request rejected")
        requests.append((args, output, output.read_bytes()))
        output.unlink()
    ready = Barrier(len(requests), timeout=30)

    def compile_request(request):
        args, output, expected = request
        if invoke(*args, emit=True, ready=ready) or output.read_bytes() != expected:
            raise AssertionError(f"concurrent request changed IR for {output}")

    with ThreadPoolExecutor(max_workers=len(requests)) as pool:
        list(pool.map(compile_request, requests))


def check(compiler):
    invoke = load_driver(compiler)
    with TemporaryDirectory() as directory:
        source = Path(directory) / "session.t"
        output = source.with_suffix(".ll")
        source.write_text("def main(): Int = 42\n", encoding="utf-8")
        if invoke("--verify", "--verify-frame", source):
            raise RuntimeError("valid verifier options rejected")
        if invoke("--frame-extended", source) != 1:
            raise RuntimeError("invalid verifier options accepted")
        for flags in (["-g"], [], ["-g"]):
            output.unlink(missing_ok=True)
            if invoke("--emit-ir", *flags, source, "-o", output, emit=True):
                raise RuntimeError("previous invocation changed option parsing")
            ir = output.read_text(encoding="utf-8")
            if ("!DICompileUnit" in ir) != bool(flags) or ir.count("define i32 @main(") != 1:
                raise RuntimeError("IR or debug metadata leaked between invocations")
        def emit(code, *flags, failure=None):
            source.write_text(code, encoding="utf-8")
            output.unlink(missing_ok=True)
            try:
                status = invoke("--emit-ir", *flags, source, "-o", output, emit=True)
            except RuntimeError as error:
                if failure and str(error).startswith(failure + " failed") and not output.exists():
                    return None
                raise
            if status or failure:
                raise AssertionError((status, failure, code))
            return output.read_bytes()

        code = """macro identity { ($x:expr) => { $x }; }
def main(): Int {
    val items = new Int[2];
    items[0] = identity!(42);
    return items[0];
}
"""
        expected = emit(code)
        subprocess.run([compiler, "--emit-ir", source, "-o", output], check=True, timeout=60)
        if output.read_bytes() != expected:
            raise AssertionError("batch and standalone IR differ")
        for bad, stage in [
            ('import macro "missing.t";\ndef main(): Int = 1', "imports"),
            ("def main(): Int {", "parse"),
            ("def main(): Int = missingName", "types"),
            ("def main(): Int = commandLineArgCount(1)", "codegen"),
        ]:
            emit(bad, failure=stage)
            if emit(code) != expected:
                raise AssertionError(f"request after {stage} failure changed IR")

        root = source.parent / "extra"
        module = root / "session" / "provider.t"
        module.parent.mkdir(parents=True)
        module.write_text("def provider(): Int = 17\n", encoding="utf-8")
        imported = "import session.provider;\ndef main(): Int = provider()"
        target = emit(imported, "--lib-path", root)
        emit(imported, failure="types")
        if emit(imported, "--lib-path", root) != target:
            raise AssertionError("import roots leaked across requests")

        macro = source.with_name("answer.t")
        macro.write_text("import std.macro;\nimport session.provider;\n[@Macro]\n"
                         "def answer(input: TokenStream): TokenStream = tokens().int(provider())\n",
                         encoding="utf-8")
        use_macro = 'import macro "answer.t";\ndef main(): Int = answer!(a)'
        first = emit(use_macro, "--lib-path", root)
        if emit(use_macro, "--lib-path", root) != first:
            raise AssertionError("reusing compiled macro changed IR")
        module.write_text("def provider(): Int = 23\n", encoding="utf-8")
        if emit(use_macro, "--lib-path", root) == first:
            raise AssertionError("transitive macro change did not invalidate cache")
        if emit(code) != expected:
            raise AssertionError("macro state leaked into the following request")
        check_concurrent(invoke, source.parent)
        check_nested_arguments(compiler, source.parent)
    print("compiler session isolation passed")


if __name__ == "__main__":
    compiler = Path(sys.argv[1]).resolve(strict=True)
    if len(sys.argv) == 2:
        check(compiler)
    elif len(sys.argv) == 6 and sys.argv[5] == "--link":
        source, output, report = map(Path, sys.argv[2:5])
        timings = {}
        if load_driver(compiler)("--emit-exe", "--link-path", compiler.parent, source, "-o", output,
                                 emit=True, timings=timings, link=True):
            raise RuntimeError("compiler rejected link profiling request")
        report.write_text(json.dumps(timings), encoding="utf-8")
    elif len(sys.argv) == 6:
        source, output, report = map(Path, sys.argv[2:5])
        result = batch(compiler, source, output, int(sys.argv[5]))
        report.write_text(json.dumps(result), encoding="utf-8")
    else:
        source, output, report = map(Path, sys.argv[2:])
        timings = {}
        if load_driver(compiler)("--emit-ir", source, "-o", output, emit=True, timings=timings):
            raise RuntimeError("compiler rejected profiling request")
        report.write_text(json.dumps(timings), encoding="utf-8")
