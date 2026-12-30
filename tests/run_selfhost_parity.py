import argparse
import json
import os
import re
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
    "grammar/expressions/block_return.t",
    "grammar/expressions/block_return_missing.error.t",
    "grammar/expressions/block_return_type.error.t",
    "grammar/declarations/objects.t",
    "positive/11_tensor/130_tensor_view.csec",
    "positive/11_tensor/131_add_axis.csec",
    "positive/11_tensor/133_view_reduction.csec",
    "positive/11_tensor/135_latex_tensor.csec",
    "positive/11_tensor/136_latex_products.csec",
    "positive/11_tensor/137_latex_broadcast.csec",
    "positive/11_tensor/139_math_block.csec",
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


def compiler_library(compiler):
    bundled = compiler.parent / "lib"
    return str(bundled if (bundled / "std/memory.csec").is_file() else ROOT / "lib")


def diagnostics(result):
    return b"\n".join(line for line in (result.stdout + result.stderr).splitlines()
                      if not line.startswith(b"get current directory: ")
                      and line != b"Parsing completed successfully.")


META_CASES = {"metaprogramming/" + case["source"]: case for case in
              json.loads((TESTS / "metaprogramming/cases.json").read_text(encoding="utf8"))}


def check_expansion(source, result):
    expected = source.with_suffix(".expected").read_text(encoding="utf8").rstrip()
    if result.returncode or result.stderr or diagnostics(result).decode().rstrip() != expected:
        raise AssertionError((source, result))


def emission_error(case, result, ir, expected):
    valid = not ir.exists() if expected else ir.is_file() and ir.stat().st_size > 0
    if result.returncode != expected or not valid:
        return f"exit {result.returncode}, IR present={ir.exists()}, {diagnostics(result)[:300]!r}"
    if expected:
        message = diagnostics(result)
        problem = rejection_error(case, message)
        if problem:
            return f"{problem}: {message[:300]!r}"
    return None


def rejection_error(name, message):
    if not message.strip():
        return "missing diagnostic"
    if name in {"grammar/expressions/block_return_type.error.t", "grammar/expressions/block_return_missing.error.t"}:
        if b"return type mismatch" not in message:
            return "expected an incompatible nested return"
    if name == "grammar/declarations/region_without_grant.error.t":
        if b"region 'Status' not authorized by --memory-map" not in message:
            return "expected a missing memory grant for Status"
    if name in META_CASES:
        case = META_CASES[name]
        codes = re.findall(rb"\b(?:CE|TM)_[A-Z_]+\b", message)
        location = f"{Path(name).name}:{case['line']}:{case['col']}:"
        if (codes != [case["error"].encode()] or case.get("detail", "").encode() not in message or
                not any(location.encode() in line and codes[0] in line for line in message.splitlines())):
            return f"expected {case['error']} at {location}"
    if name.startswith("macros/negative/"):
        path = TESTS / name
        lines = path.read_text(encoding="utf-8-sig").splitlines()
        expected = next((s.removeprefix("// expect-error: ") for s in lines if s.startswith("// expect-error: ")), "")
        if not expected and Path(str(path) + ".error").is_file():
            expected = Path(str(path) + ".error").read_text(encoding="utf8").strip()
        if not expected or expected.encode() not in message:
            return f"expected macro diagnostic {expected!r}"
        for line in lines:
            if line.startswith("// expect-line: "):
                number = int(line.split(": ", 1)[1])
                if not re.search(rb"\bline " + str(number).encode() + rb"\b", message):
                    return f"expected error on line {number}"
            if line.startswith("// expect-absent: ") and line.split(": ", 1)[1].encode() in message:
                return f"unexpected diagnostic fragment: {line}"
    return None


def compare_cli(native, selfhost, run, static):
    arguments = ("two words", "--last")

    def check_program(result):
        if result.returncode != 17 or result.stdout.splitlines() != [b"two words", b"--last"] or result.stderr:
            raise AssertionError(result)

    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "cli sample.t"
        source.write_text("def main(args: Array[String]): Int { for (arg <- args) { println(arg); } return 17; }",
                          encoding="utf8")

        def check(*options, status=0, stdin=b"", marker=b"", output=None, default_output=False, temp=None):
            results = []
            for compiler in (native, selfhost):
                args = list(options)
                if output:
                    output.unlink(missing_ok=True)
                    if not default_output:
                        args.extend(["-o", output])
                result = run(compiler, *args, stdin=stdin, temp=temp)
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
                    if output.suffix == ".exe" or default_output:
                        if "--static" in options and any(output.parent.glob("*System.Native.*")):
                            raise AssertionError(f"{compiler} copied the runtime for a static program")
                        check_program(run(output, *arguments))
                    if "--emit-ir" in options or "-S" in options:
                        ir = output.read_bytes()
                        if b"!DICompileUnit" not in ir:
                            raise AssertionError(f"missing debug info from {compiler}")
                results.append((streams, ir))
            if results[0] != results[1]:
                raise AssertionError(f"CLI output differs for {options}")

        check("--help", marker=b"Usage:")
        check("-h", marker=b"Usage:")
        check("--mangle", "itanium", "int add(int, int)", marker=b"_Z")
        check("--mangle", "msvc", "int add(int, int)", marker=b"?add")
        check("--parse-only", "--strict-ownership", "--macro-depth=64", source)
        check("--syntax-only", "--no-strict-ownership", "--experimental-deferred-lambda", source)
        check("--lib-path", ROOT / "lib", "-march=native", "-O3", "--run", source, "--", *arguments, status=17)
        check("--repl", source, status=1, marker=b"interactive session")
        check("--link-lib", status=1, marker=b"Missing library")
        check("--link-path", status=1, marker=b"Missing path")
        check("--memory-map", status=1, marker=b"Expected a single")
        check("--hot-entry=", status=1, marker=b"requires a function name")
        check("--verify-timeout", status=1, marker=b"Missing milliseconds")
        check("--frame-ir", status=1, marker=b"Missing path")
        check("--frame-checker", "missing", source, status=1, marker=b"requires --verify-frame")
        check("--frame-extended", source, status=1, marker=b"requires --verify-frame")
        check("--verify-frame", "--audit-frame", source, status=1, marker=b"mutually exclusive")
        check("--lib-path", status=1, marker=b"requires a directory")
        check("--syntax-only", stdin=os.fsencode(source) + b"\n", marker=b"Input file path:")
        check(status=1, marker=b"No input file provided.")
        check(stdin=os.fsencode(source) + b"\n", marker=b"Input file path:", default_output=True,
              output=source.with_suffix(".exe" if os.name == "nt" else ""))
        check("--run", source, "--", *arguments, status=17)
        for level in ("-O0", "-O1", "-O", "-O2"):
            check(level, "--run", source, "--", *arguments, status=17)
        protected = [source.with_suffix(suffix) for suffix in (".tmp.ll", ".tmp.tmp.ll", ".tmp.o", ".tmp.obj")]
        for path in protected:
            path.write_bytes(b"existing file")
        check("--emit-obj", source, output=source.with_suffix(".o"))
        check("-c", source, output=source.with_suffix(".o"))
        check("--emit-exe", source, output=source.with_suffix(".exe"))
        special = source.parent / "literal %TESS_TEST_PATH% $TESS_TEST_PATH \uce90\uc2dc"
        special.mkdir()
        check("--emit-exe", source, output=special / "cli output.exe", temp=special)
        check("--link-path", native.parent, "--link-lib", "System.Native", source,
              output=source.with_suffix(".exe"))
        if static:
            standalone = source.parent / "static" / "standalone.exe"
            standalone.parent.mkdir()
            for suffix in (".runtime.o", ".runtime.obj"):
                path = standalone.with_suffix(suffix)
                path.write_bytes(b"existing file")
                protected.append(path)
            check("--static", "--emit-exe", source, marker=b"(static runtime)", output=standalone)
        for path in protected:
            if not path.is_file() or path.read_bytes() != b"existing file":
                raise AssertionError(f"linking modified a neighboring file: {path}")
        check("--emit-obj", source, "-o", source.parent / "missing" / "output.o",
              status=1, marker=b"Failed to open object file")
        check("-g", "--emit-ir", source, output=source.with_suffix(".ll"))
        check("-g", "-S", source, output=source.with_suffix(".ll"))
        check("--expand", source, marker=b"def main")
        check("--emit-ir", "-o", status=1, marker=b"Missing output path")
        source.write_text("def main(): Int { return ([)]; }", encoding="utf8")
        ast = source.with_suffix(".ast")
        bad = run(selfhost, source, ast, "ast")
        if bad.returncode != 1 or ast.exists() or b"parse failed" not in bad.stdout + bad.stderr:
            raise AssertionError(bad)
        source.write_text("import std.thread\ndef main(): Int { "
                          "val task = threadStart([=]() -> { threadSleep(180000); return 7; }); "
                          "if (task == 0) { return 1; } return 23; }", encoding="utf8")
        check("--run", source, status=23)
        for compiler in (native, selfhost):
            ir = source.with_suffix(".ll")
            ir.unlink(missing_ok=True)
            result = run(compiler, "--emit-ir", source, "-o", ir)
            if result.returncode or not ir.is_file():
                raise AssertionError(result)
            for _ in range(3):
                result = run(compiler, "--run-ir", ir)
                if result.returncode != 23:
                    raise AssertionError(result)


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
    for name, case in META_CASES.items():
        cases[name] = int("error" in case)
    for source in (TESTS / "metaprogramming_extra/inference").glob("I*.t"):
        cases[source.relative_to(TESTS).as_posix()] = int(source.stem in {"I01", "I02", "I03"})
    return cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("selfhost", type=Path)
    parser.add_argument("--all", action="store_true", help="compare all grammar suites and run targeted fixtures")
    parser.add_argument("--frontend", action="store_true", help="compare syntax status and diagnostics before IR generation")
    parser.add_argument("--cli", action="store_true", help="also compare native-style command-line modes")
    parser.add_argument("--static", action="store_true", help="also build and run statically linked programs")
    args = parser.parse_args()
    native = args.native.resolve(strict=True)
    selfhost = args.selfhost.resolve(strict=True)
    env = dict(os.environ, CSEC_LIB_PATH=str(ROOT / "lib"))
    cases = grammar_cases() if args.all else {case: int("negative/" in case or case.endswith(".error.t")) for case in SMOKE}

    def run(*command, stdin=b"", cache=None, temp=None):
        compiler = command[0]
        process_env = dict(env, TESS_LIB_PATH=compiler_library(compiler),
                           PATH=str(compiler.parent) + os.pathsep + env["PATH"])
        if cache:
            process_env["CSEC_CACHE"] = cache
        if temp:
            process_env.update(TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), TESS_TEST_PATH="expanded")
        return subprocess.run(command, cwd=ROOT, env=process_env, input=stdin, capture_output=True,
                              timeout=240 if "--static" in command else 120)

    def compare(case):
        source = (ROOT / "tests" / case).resolve(strict=True)
        expected = cases[case]
        try:
            with tempfile.TemporaryDirectory() as tmp:
                if args.frontend or case.endswith(".parse.t"):
                    a, b = (run(compiler, "--syntax-only", source, cache=tmp) for compiler in (native, selfhost))
                    if a.returncode not in (0, 1) or (a.returncode and not expected):
                        return f"unexpected native syntax result: {a.returncode}, {diagnostics(a)[:300]!r}"
                    if a.returncode and not diagnostics(a).strip():
                        return "missing native syntax diagnostic"
                    if (a.returncode, diagnostics(a)) != (b.returncode, diagnostics(b)):
                        return (f"syntax mismatch: native {a.returncode} {diagnostics(a)[:300]!r}, "
                                f"selfhost {b.returncode} {diagnostics(b)[:300]!r}")
                    if args.frontend and (not expected or a.returncode):
                        for mode, header in (("ast", b"Program"), ("symbols", b"Symbols")):
                            output = Path(tmp) / f"source.{mode}"
                            dump = run(selfhost, source, output, mode, cache=tmp)
                            if dump.returncode != a.returncode or output.exists() != (not a.returncode):
                                return f"{mode} status {dump.returncode}, output {output.exists()}, {diagnostics(dump)[:300]!r}"
                            if not a.returncode and header not in output.read_bytes().splitlines():
                                return f"missing {mode} header"
                            if mode == "ast" and source.name == "135_latex_tensor.csec":
                                formulas = [line for line in output.read_bytes().splitlines() if b"$" in line]
                                if len(formulas) != 4 or any(line.count(b"$") != 2 for line in formulas):
                                    return f"incomplete LaTeX statements: {formulas!r}"
                    return None
                left = Path(tmp) / "native.ll"
                right = Path(tmp) / "selfhost.ll"
                a = run(native, "--emit-ir", source, "-o", left, cache=tmp)
                b = run(selfhost, source, right, "llvm", cache=tmp)
                for name, result, ir in (("native", a, left), ("selfhost", b, right)):
                    problem = emission_error(case, result, ir, expected)
                    if problem:
                        return f"{name} {problem}"
                if expected:
                    if diagnostics(a) != diagnostics(b):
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
    label = "Frontend" if args.frontend else "Selfhost"
    print(f"{label} parity: {len(cases) - failed}/{len(cases)} passed")
    if args.cli or args.static:
        compare_cli(native, selfhost, run, args.static)
        compare_repl(native, selfhost, run)
        print("Selfhost CLI and REPL parity passed")
    return int(failed != 0)


if __name__ == "__main__":
    raise SystemExit(main())
