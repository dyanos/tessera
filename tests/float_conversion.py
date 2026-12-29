import ctypes as c
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


CASES = []
for kind, one, midpoint, up, tenth, large, tiny, maximum in [
    ("Float", 0x3f800000, "1.000000059604644775390625", "1.0000001",
     0x3dcccccd, 0x42f63333, "1e-45", "3.4028235e+38"),
    ("Double", 0x3ff0000000000000, "1.00000000000000011102230246251565404236316680908203125",
     "1.0000000000000002", 0x3fb999999999999a, 0x405ec66666666666, "5e-324", "1.7976931348623157e+308"),
]:
    single = kind == "Float"
    CASES.extend([
        (kind, "0.1", tenth, "0.1"),
        (kind, "123.1", large, "123.1"),
        (kind, "-0.0", 1 << (31 if single else 63), "-0"),
        (kind, tiny, 1, tiny),
        (kind, maximum, 0x7f7fffff if single else 0x7fefffffffffffff, maximum),
        (kind, midpoint[:-1] + "4999999", one, "1"),
        (kind, midpoint, one, "1"),
        (kind, midpoint + "000001", one + 1, up),
    ])


def bits(kind, value):
    return int.from_bytes(struct.pack("<f" if kind == "Float" else "<d", value), "little")


def bind(lib, name, result, *args):
    fn = getattr(lib, "csec_" + name)
    fn.argtypes = args
    fn.restype = result
    return fn


def check_runtime(lib, check):
    h, s = c.c_longlong, c.c_char_p
    parse = bind(lib, "json_parse_strict", h, s)
    release = bind(lib, "json_free", None, h)
    matches = bind(lib, "json_matches", c.c_int, h, s, s)
    string = bind(lib, "json_get_string", c.c_void_p, h, s)
    free = bind(lib, "string_release", None, c.c_void_p)
    for kind, decimal, expected, shortest in CASES:
        single = kind == "Float"
        ty = c.c_float if single else c.c_double
        suffix = "float" if single and hasattr(lib, "csec_json_get_float") else "double"
        abi = c.c_float if suffix == "float" else c.c_double
        read = bind(lib, "json_get_" + suffix, abi, h, s, abi)
        put = bind(lib, "json_put_" + suffix, c.c_int, h, s, abi)
        doc = parse(decimal.encode())
        label = kind + " " + decimal
        check("matches " + label, matches(doc, b"", kind.encode()), 1)
        check("parse " + label, bits(kind, read(doc, b"", 42)), expected)
        release(doc)
        out = parse(b"{}")
        value = ty.from_buffer_copy(expected.to_bytes(c.sizeof(ty), "little")).value
        assert put(out, b"x", value)
        ptr = string(out, b"x")
        check("format " + label, c.string_at(ptr).decode(), shortest)
        free(ptr)
        check("roundtrip " + label, bits(kind, read(out, b"x", 42)), expected)
        release(out)
    fmt = bind(lib, "format_double", c.c_void_p, c.c_double, s)
    ptr = fmt(123.1, b".20f")
    check("precision", c.string_at(ptr), b"123.09999999999999431566")
    free(ptr)


def main():
    compiler = Path(sys.argv[1]).resolve()
    failures = []
    def check(name, got, expected):
        if got != expected:
            failures.append((name, got, expected))
    library = {"win32": "System.Native.dll", "darwin": "libSystem.Native.dylib"}.get(sys.platform, "libSystem.Native.so")
    check_runtime(c.CDLL(str(compiler.with_name(library))), check)
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "format.t"
        lines = ["def main(): Int {"]
        for i, (kind, decimal, _, shortest) in enumerate(CASES, 1):
            lines.append(f"val v{i}: {kind} = {decimal};")
            lines.append(f'if ("${{v{i}:r}}" != "{shortest}") {{ return {i}; }}')
        src.write_text("\n".join(lines + ["return 0; }"]), encoding="ascii")
        check("shortest interpolation", subprocess.run([compiler, "--run", src]).returncode, 0)
        lines = ["def main(): Int {"]
        expected_lines = []
        for i, (kind, decimal, _, shortest) in enumerate(CASES, 1):
            lines.extend([f"val v{i}: {kind} = {decimal};", f"println(v{i});", f'println("" + v{i});'])
            expected_lines.extend([shortest, shortest])
        lines.append('println("${123.1:.6f}");')
        expected_lines.append("123.100000")
        src.write_text("\n".join(lines + ["return 0; }"]), encoding="ascii")
        run = subprocess.run([compiler, "--run", src], stdout=subprocess.PIPE, text=True, check=True)
        check("print and concatenate", run.stdout.splitlines()[-len(expected_lines):], expected_lines)
    for failure in failures:
        print(*failure)
    print(len(failures), "failures")
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
