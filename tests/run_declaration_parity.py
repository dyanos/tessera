import argparse
import os
import subprocess
import tempfile
from lambda_higher_order import examples as higher_order_examples
from lambda_scalars import examples as scalar_examples
from lambda_ownership import examples as ownership_examples
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def examples(experimental):
    for line in (ROOT / "tests/expected_results.txt").read_text(encoding="utf8").splitlines():
        if line.startswith("tests/positive/09_functional/"):
            filename, _, expected = line.split()
            path = ROOT / filename
            yield path.stem, path.read_text(encoding="utf8"), int(expected)
    yield from scalar_examples()
    yield from ownership_examples()
    yield from higher_order_examples()
    yield "higher_order", "def apply(f: (Double) => Double, x: Double): Double { return f(x); } def main(): Int { val g = [=](y: Double) -> { return y + 1.0; }; if (apply(g, 2.5) == 3.5) { return 7; } return 2; }", 7
    if experimental:
        yield "late_double", "def main(): Int { val f: (Double) => Double; val y: Double = 1.5; f = [=](x: Double) -> { return x+y; }; if (f(2.0) == 3.5) { return 7; } return 2; }", 7
    for fixture in ("251_nested_types.csec", "252_deferred_val.csec"):
        path = ROOT / "tests/positive/14_language" / fixture
        yield path.stem, path.read_text(encoding="utf8"), 0
    for folder in ("negative/01_declarations", "semantic_negative"):
        for path in sorted((ROOT / "tests" / folder).glob("*.csec")):
            if path.stem.startswith("deferred_") or path.stem in {"duplicate_nested_type", "nested_outer_capture"}:
                yield path.stem, path.read_text(encoding="utf8"), None
    yield "no_body", "class Outer { struct Inner(n: Int); } def main(): Int { val b = new Outer.Inner(7); return b.n; }", 7
    yield "collision", "class A { class Inner(n: Int) {} } class __nested_3(v: Int) {} def main(): Int { val b = new A.Inner(7); return b.n; }", 7
    yield "field_order", "class T { val y: Int = x + 2; val x: Int; def get(): Int { return y; } } def main(): Int { val t = new T(3); return t.get(); }", 5
    yield "field_shadow", "class T { val x: Int; def f(): Int { val x = 9; return x; } } def main(): Int { val a = new T(1); return a.f(); }", 9
    yield "field_param", "class T { val x: Int; } def change(t: T): Int { t.x = 9; return t.x; } def main(): Int = 0", None
    yield "named_arg", "class T { val x: Int; } def main(): Int { val x: Int; val t = new T(x = 3); return x; }", None
    yield "nested_slot", "class A { struct B(x: Int) {} } def main(): Int { val b: A.B; b = new A.B(7); return b.x; }", 7
    yield "return_type", 'def text(): String = "abc"\ndef main(): Int { val n: Int; n = text(); return n; }', None
    yield "late_array", "def main(): Int { val a: Array[Int]; a = [2, 3]; return a[1]; }", 3
    yield "immediate_closure", "def main(): Int { val f = [=](a: Int) -> { return a + 1; }; return f(2); }", 3
    yield "late_closure", "def main(): Int { val f: (Int) => Int; val y = 3; f = [=](a: Int) -> { return a + y; }; return f(2); }", 5 if experimental else None
    for condition, expected in (("true", 5), ("false", 4)):
        source = "def main(): Int { val f: (Int) => Int; val y = 3; if (" + condition + ") { f = [=](a: Int) -> { return a + y; }; } else { f = [=](a: Int) -> { return a * 2; }; } return f(2); }"
        yield "branch_lambda_" + condition, source, expected if experimental else None
    yield "lambda_grouped", "def main(): Int { val f: ((Int) => Int); f = [=](a: Int) -> { return a; }; return f(6); }", 6 if experimental else None
    yield "lambda_arity", "def main(): Int { val f: (Int) => Int; f = [=]() -> { return 1; }; return f(2); }", None
    yield "lambda_field", "class Store { val f: (Int) => Int; } def main(): Int { return 0; }", 0 if experimental else None
    yield "lambda_unset", "def main(): Int { val f: (Int) => Int; if (false) { f = [=](a: Int) -> { return a; }; } return f(2); }", None
    yield "lambda_twice", "def main(): Int { val f: (Int) => Int; f = [=](a: Int) -> { return a; }; f = [=](a: Int) -> { return a; }; return 0; }", None
    for name, body, expected in [
        ("variable_type", 'val y: String = "s"; x = y; return x;', None),
        ("match_ok", "1 match { case 1 => { x = 2; } case _ => { x = 3; } } return x;", 2),
        ("match_read", "2 match { case 1 => { x = 2; } case _ => { return x; } } return x;", None),
        ("closure_read", "val f = [=]() -> { return 0; }; return x;", None),
        ("closure_write", "val f = [=]() -> { return 0; }; x = 1; x = 2; return x;", None),
        ("compound", "x = 1; x |= 2; return x;", None),
        ("shadow", "if (true) { val x = 4; } x = 2; return x;", 2),
        ("newline", "x = 4\nreturn x;", 4),
        ("early", "if (false) { return 1; } else { x = 2; } return x;", 2),
    ]:
        yield name, "def main(): Int { val x: Int; " + body + " }", expected


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("selfhost", type=Path)
    args = parser.parse_args()
    native = args.native.resolve()
    compiler = args.selfhost.resolve()
    os.environ["PATH"] = str(native.parent) + os.pathsep + os.environ["PATH"]
    failures = []
    with tempfile.TemporaryDirectory() as directory:
        def run(command, check_leaks=False):
            env = dict(os.environ, CSEC_LEAK_CHECK="1") if check_leaks else None
            return subprocess.run(command, cwd=directory, capture_output=True, timeout=60, env=env)

        cases = ((flag, case) for flag in (False, True) for case in examples(flag))
        for count, (experimental, (name, source, expected)) in enumerate(cases, 1):
            options = ["--experimental-deferred-lambda"] if experimental else []
            name = ("experimental_" if experimental else "default_") + name
            path = Path(directory) / (name + ".csec")
            path.write_text(source, encoding="utf8")
            for engine in ("native", "selfhost"):
                ir = path.with_suffix("." + engine + ".ll")
                command = [native, *options, "--emit-ir", "-o", ir, path] if engine == "native" else [compiler, path, ir, "llvm", *options]
                result = run(command)
                if expected is None:
                    diagnostic = (result.stdout + result.stderr).lower()
                    gated = not experimental and ("lambda_" in name or "late_closure" in name)
                    if result.returncode == 1 and not ir.exists() and b"error" in diagnostic and (not gated or b"--experimental-deferred-lambda" in diagnostic):
                        continue
                elif result.returncode == 0 and ir.is_file():
                    check_leaks = engine == "selfhost" and name.endswith(("string_concat", "string_escape", "returned_closure", "transitive_value_escape"))
                    result = run([native, "--run-ir", ir], check_leaks)
                    diagnostic = b"csec-leak-check: 0 block(s), 0 byte(s) not freed" if check_leaks else b""
                    if result.returncode == expected and result.stderr.strip() == diagnostic:
                        continue
                detail = (result.stderr or result.stdout).decode(errors="replace").splitlines()
                failures.append((engine, name, result.returncode, detail[:2]))
    for failure in failures:
        print(*failure)
    print(f"{count} cases per compiler, {len(failures)} failures")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
