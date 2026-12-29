import ctypes
import json
import os
from pathlib import Path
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

    def invoke(*args, emit=False, timings=None):
        argv = (ctypes.c_char_p * len(args))(*map(os.fsencode, args))
        result = begin(os.fsencode(compiler), len(args), argv, False)
        if result != -1:
            return result
        try:
            if emit:
                for stage in passes.split():
                    run = getattr(api, "tess_pass_" + stage)
                    start = perf_counter_ns()
                    if run():
                        raise RuntimeError(f"{stage} failed for {args}")
                    if timings is not None:
                        timings[stage] = (perf_counter_ns() - start) / 1_000_000
            return 0
        finally:
            api.tess_pass_end(0)

    return invoke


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
    print("compiler session isolation passed")


if __name__ == "__main__":
    compiler = Path(sys.argv[1]).resolve(strict=True)
    if len(sys.argv) == 2:
        check(compiler)
    else:
        source, output, report = map(Path, sys.argv[2:])
        timings = {}
        if load_driver(compiler)("--emit-ir", source, "-o", output, emit=True, timings=timings):
            raise RuntimeError("compiler rejected profiling request")
        report.write_text(json.dumps(timings), encoding="utf-8")
