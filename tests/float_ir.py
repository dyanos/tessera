import ctypes
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from float_conversion import CASES, bind


LITERALS = CASES + [
    ("Double", "0.1f", 0x3fb99999a0000000, None),
    ("Double", "1e-45f", 0x36a0000000000000, None),
]


def module(functions):
    body = ["define i32 @main() {", "  %count = add i32 0, 0"]
    count = "%count"
    for i, (kind, _, expected, _) in enumerate(LITERALS):
        ty, bits = ("float", "i32") if kind == "Float" else ("double", "i64")
        body.extend([
            f"  %v{i} = call {ty} @probe{i}()",
            f"  %b{i} = bitcast {ty} %v{i} to {bits}",
            f"  %bad{i} = icmp ne {bits} %b{i}, {expected}",
            f"  %err{i} = zext i1 %bad{i} to i32",
            f"  %count{i} = add i32 {count}, %err{i}",
        ])
        count = f"%count{i}"
    return "\n".join([*functions, *body, f"  ret i32 {count}", "}"])


def check(tess, interpreter, library, directory):
    runtime = ctypes.CDLL(str(library))
    tokenize = bind(runtime, "tokenize_source", ctypes.c_void_p, ctypes.c_char_p)
    generate = bind(runtime, "generate_llvm_function_definition", ctypes.c_void_p,
                    ctypes.c_void_p, ctypes.c_int)
    free = bind(runtime, "free", None, ctypes.c_void_p)
    declarations = [f"def probe{i}(): {kind} = {decimal};"
                    for i, (kind, decimal, _, _) in enumerate(LITERALS)]
    src = directory / "literal.t"
    ir = directory / "literal.ll"
    src.write_text("\n".join([*declarations, "def main(): Int = 0;"]), encoding="ascii")
    subprocess.run([tess, "--emit-ir", src, "-o", ir], check=True)
    native = re.findall(r"^define (?:float|double) @_probe\d+\(\).*?^}",
                        ir.read_text(encoding="utf8"), re.M | re.S)
    if len(native) != len(LITERALS):
        raise RuntimeError("Missing LLVM literal definitions")
    native = [f.replace("@_probe", "@probe") for f in native]
    tokens = [tokenize(d.encode()) for d in declarations]
    legacy = []
    for token in tokens:
        definition = generate(token, 0)
        legacy.append(ctypes.string_at(definition).decode())
        free(definition)
    for token in tokens:
        free(token)
    failures = 0
    for name, functions in (("compiler", native), ("runtime emitter", legacy)):
        ir.write_text(module(functions), encoding="ascii")
        engines = (("JIT", [tess, "--run-ir", ir]),
                   ("interpreter", [interpreter, "--jit-kind=mcjit", "--force-interpreter", ir]))
        for engine, command in engines:
            status = subprocess.run(command).returncode
            print(f"{name} {engine}: {status} errors for {len(LITERALS)} literals")
            failures += status != 0
    return bool(failures)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit("usage: float_ir.py tess lli System.Native")
    paths = [Path(arg).resolve() for arg in sys.argv[1:]]
    cwd = Path.cwd()
    with tempfile.TemporaryDirectory() as tmp:
        try:
            os.chdir(tmp)
            sys.exit(check(*paths, Path(tmp)))
        finally:
            os.chdir(cwd)
