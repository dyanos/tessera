import argparse
import json
import os
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SUITES = ("positive", "semantic_positive", "negative", "semantic_negative", "selfhost_concurrency",
          "async", "microthread", "strict_ownership", "regressions", "macros", "stdlib")
TESTS = ROOT / "tests"
SMOKE = {
    "grammar/expressions/string_return_match.t",
    "grammar/declarations/objects.t",
    "positive/11_tensor/130_tensor_view.csec",
    "positive/11_tensor/131_add_axis.csec",
    "positive/11_tensor/133_view_reduction.csec",
    "positive/14_language/220_escaping_closures.csec",
    "positive/14_language/245_option_shorthand.csec",
    "positive/14_language/249_array_chain.csec",
    "positive/14_language/251_nested_types.csec",
    "positive/14_language/252_deferred_val.csec",
    "positive/14_language/253_pipeline_dispatch.csec",
    "negative/03_control_flow/031_match_multiple_statements.csec",
    "semantic_negative/tensor_axis_invalid.csec",
    "semantic_negative/tensor_view_escape.csec",
}


def diagnostics(result):
    return b"\n".join(line for line in (result.stdout + result.stderr).splitlines()
                      if not line.startswith(b"get current directory: ")
                      and line != b"Parsing completed successfully.")


def compare_cli(native, selfhost, run, static):
    arguments = ("two words", "--last")

    def check_program(result):
        if result.returncode != 17 or result.stdout.splitlines() != [b"two words", b"--last"] or result.stderr:
            raise AssertionError(result)

    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "cli sample.t"
        source.write_text("def main(args: Array[String]): Int { for (arg <- args) { println(arg); } return 17; }",
                          encoding="utf8")

        def check(*options, status=0, stdin=b"", marker=b"", output=None):
            results = []
            for compiler in (native, selfhost):
                args = list(options)
                if output:
                    output.unlink(missing_ok=True)
                    args.extend(["-o", output])
                result = run(compiler, *args, stdin=stdin)
                if result.returncode != status or marker not in result.stdout + result.stderr:
                    raise AssertionError(result)
                if status == 17:
                    check_program(result)
                streams = tuple(stream.replace(os.fsencode(compiler), b"compiler")
                                for stream in (result.stdout, result.stderr))
                ir = None
                if output:
                    if not output.is_file() or not output.stat().st_size:
                        raise AssertionError(f"{compiler} did not emit {output}")
                    if "--emit-exe" in options:
                        check_program(run(output, *arguments))
                    if "--emit-ir" in options:
                        ir = output.read_bytes()
                        if b"!DICompileUnit" not in ir:
                            raise AssertionError(f"missing debug info from {compiler}")
                results.append((streams, ir))
            if results[0] != results[1]:
                raise AssertionError(f"CLI output differs for {options}")

        check("--help", marker=b"Usage:")
        check("--syntax-only", stdin=os.fsencode(source) + b"\n", marker=b"Input file path:")
        check("--run", source, "--", *arguments, status=17)
        check("-O2", "--run", source, "--", *arguments, status=17)
        check("--emit-obj", source, output=source.with_suffix(".o"))
        check("--emit-exe", source, output=source.with_suffix(".exe"))
        if static:
            check("--static", "--emit-exe", source, output=source.with_suffix(".exe"))
        check("-g", "--emit-ir", source, output=source.with_suffix(".ll"))
        check("--expand", source, marker=b"def main")
        check("--emit-ir", "-o", status=1, marker=b"Missing output path")


def compare_repl(native, selfhost, run):
    commands = b"""/* first
continued */ println("once")
var x = 2
def add(n: Int): Int {
    return x + n;
}
val snapshot = add(3)
x = 7
add(3)
snapshot
var label = "Tess" + "era"
label = label + "!"
label
:reset
x
1 + 2
:quit
println("unreachable")
"""
    for compiler in (native, selfhost):
        result = run(compiler, "--repl", stdin=commands)
        lines = result.stdout.replace(b"tess> ", b"").replace(b"... ", b"").splitlines()
        if result.returncode or lines != [b"once", b"10", b"5", b"Tessera!", b"3"]:
            raise AssertionError(result)
        if b"undefined name 'x'" not in result.stderr or result.stderr.count(b"error:") != 1:
            raise AssertionError(result)
        history = run(compiler, "--repl", stdin=b"2 + 3\n:history\n")
        if history.returncode or b"1  2 + 3" not in history.stdout or history.stderr:
            raise AssertionError(history)


def grammar_cases():
    cases = {}
    for source in (TESTS / "grammar").rglob("*.t"):
        cases[source.relative_to(TESTS).as_posix()] = int(source.name.endswith(".error.t"))
    for suite in SUITES:
        folder = TESTS / suite
        subfolders = [folder / "positive", folder / "negative"] if (folder / "positive").is_dir() else [folder]
        for sub in subfolders:
            for source in sub.rglob("*"):
                if source.suffix not in (".t", ".csec"):
                    continue
                name = source.relative_to(TESTS).as_posix()
                if name not in {"positive/14_language/partial_types.t", "positive/06_templates/generic_operators.t"}:
                    cases[name] = int(sub.name.endswith("negative"))
    for case in json.loads((TESTS / "metaprogramming/cases.json").read_text(encoding="utf8")):
        cases["metaprogramming/" + case["source"]] = int("error" in case)
    for source in (TESTS / "metaprogramming_extra/inference").glob("I*.t"):
        cases[source.relative_to(TESTS).as_posix()] = int(source.stem in {"I01", "I02", "I03"})
    return cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("selfhost", type=Path)
    parser.add_argument("--all", action="store_true", help="compare all grammar suites and run targeted fixtures")
    parser.add_argument("--cli", action="store_true", help="also compare native-style command-line modes")
    parser.add_argument("--static", action="store_true", help="also build and run statically linked programs")
    args = parser.parse_args()
    native = args.native.resolve(strict=True)
    selfhost = args.selfhost.resolve(strict=True)
    env = dict(os.environ, CSEC_LIB_PATH=str(ROOT / "lib"), PATH=str(native.parent) + os.pathsep + os.environ["PATH"])
    cases = grammar_cases() if args.all else {case: int("negative/" in case) for case in SMOKE}

    def run(*command, stdin=b"", cache=None):
        process_env = dict(env, CSEC_CACHE=cache) if cache else env
        return subprocess.run(command, cwd=ROOT, env=process_env, input=stdin, capture_output=True,
                              timeout=240 if "--static" in command else 120)

    def compare(case):
        source = (ROOT / "tests" / case).resolve(strict=True)
        expected = cases[case]
        try:
            with tempfile.TemporaryDirectory() as tmp:
                if case.endswith(".parse.t"):
                    for compiler in (native, selfhost):
                        parsed = run(compiler, "--syntax-only", source)
                        if parsed.returncode:
                            return f"syntax check failed: {parsed!r}"
                    return None
                left = Path(tmp) / "native.ll"
                right = Path(tmp) / "selfhost.ll"
                a = run(native, "--emit-ir", source, "-o", left, cache=tmp)
                b = run(selfhost, source, right, "llvm", cache=tmp)
                for name, result, ir in (("native", a, left), ("selfhost", b, right)):
                    artifact_ok = not ir.exists() if expected else ir.is_file() and ir.stat().st_size > 0
                    if result.returncode != expected or not artifact_ok:
                        return f"{name} exit {result.returncode}, IR present={ir.exists()}, {diagnostics(result)[:300]!r}"
                if expected:
                    if not diagnostics(a) or diagnostics(a) != diagnostics(b):
                        return f"diagnostics differ: {diagnostics(a)[:300]!r} vs {diagnostics(b)[:300]!r}"
                elif left.read_bytes() != right.read_bytes():
                    return "LLVM output differs"
                elif case in SMOKE or case.startswith("grammar/"):
                    a = run(native, "--run-ir", left)
                    b = run(selfhost, "--run-ir", right)
                    if a.returncode or b.returncode or (a.stdout, a.stderr) != (b.stdout, b.stderr):
                        return f"runtime mismatch or failure: {a!r} vs {b!r}"
        except subprocess.TimeoutExpired as error:
            return str(error)

    failed = 0
    ordered = sorted(cases)
    with ThreadPoolExecutor(max_workers=4) as pool:
        for case, error in zip(ordered, pool.map(compare, ordered)):
            if error:
                print(case, error)
                failed += 1
    print(f"Selfhost parity: {len(cases) - failed}/{len(cases)} passed")
    if args.cli or args.static:
        compare_cli(native, selfhost, run, args.static)
        compare_repl(native, selfhost, run)
        print("Selfhost CLI and REPL parity passed")
    return int(failed != 0)


if __name__ == "__main__":
    raise SystemExit(main())
