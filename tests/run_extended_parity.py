import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from collect_branch_coverage import coverage_cases
from run_selfhost_parity import ROOT, TESTS, check_expansion, compiler_library, diagnostics


RUNTIME_ERRORS = {
    "tensor_axis_size": b"addAxis bias length mismatch",
    "tensor_shape_conflict": b"argument 1 axis 2 = 3, argument 2 axis 1 = 4",
    "tensor_view_bounds": b"Tensor view index out of bounds",
    "tensor_view_dynamic": b"Tensor error: slice bounds out of range",
    "tensor_view_overflow": b"Tensor error: slice bounds out of range",
}


EXAMPLE_OUTPUTS = {
    "binary_collision_3d_einstein": b"chirps upward",
    "binary_collision_3d_einstein_latex": b"Gravitational wave confirmed",
    "feedforward_nn": b"output = [0.475000, 0.475000]",
    "fortran_array_sections": b"b[0:3] . b[3:6] = 464.000000",
}


SAMPLE_EXITS = {"sample1.csec": 50, "utf8_bom.csec": 25, "utf8_identifier.csec": 25, "utf8_nobom.csec": 25}


def native_cases(windows):
    prefixes = ("001", "002") if windows else ("003",)
    return {source for source in (TESTS / "native").glob("*.csec") if source.name.startswith(prefixes)}


def compare_verifier(run, compilers, required):
    count = 0
    for source in sorted((TESTS / "verify").glob("*.csec")):
        flags = next((line.split(":", 1)[1].split() for line in source.read_text(encoding="utf8").splitlines()
                      if line.startswith("// verify-flags:")), ["--verify"])
        expected = source.with_suffix(".expected").read_text(encoding="utf-8-sig").splitlines()
        disabled = []
        for compiler in compilers:
            check = run(compiler, *flags, source)
            disabled.append(check.returncode == 2 and b"built without Z3" in diagnostics(check))
            if disabled[-1]:
                continue
            output = [line for line in diagnostics(check).decode().splitlines() if not line.startswith("    ")]
            if output != expected or check.returncode != int(any(": error:" in line for line in expected)):
                raise AssertionError((compiler, source, check.returncode, output))
        if all(disabled) and not required and not count:
            print("All drivers report --verify unavailable without Z3")
            break
        if any(disabled):
            raise AssertionError(f"Verifier unavailable for {source}")
        count += 1
    if required and count == 0:
        raise AssertionError("No verifier fixtures were run")
    return count


def compare_verifier_modes(run, compilers, folder):
    source = folder / "frame.t"
    source.write_text("def opaque(p: &mut Int) {}\n"
                      "def main(): Int { var y = 5; opaque(&mut y); assert(y == 5); return y; }", encoding="utf8")
    modes = [
        (("--verify-timeout", "10000", "--audit-frame"), 1, b"assertion 'y == 5' may fail"),
        (("--verify", "--verify-frame", "--frame-extended"), 0, b"verified: main"),
    ]
    for flags, status, marker in modes:
        baseline = None
        for compiler in compilers:
            target = folder / "frame.ir"
            target.unlink(missing_ok=True)
            result = run(compiler, *flags, "--frame-ir", target, source)
            log = diagnostics(result)
            if result.returncode != status or marker not in log or b"opaque arg=0 NO_WRITE" not in log:
                raise AssertionError((compiler, flags, log))
            data = target.read_bytes()
            if not data.startswith(b"F1 ") or b"NO_WRITE" not in data or (baseline is not None and data != baseline):
                raise AssertionError((compiler, flags, data))
            baseline = data
    for compiler in compilers:
        missing = run(compiler, "--verify", "--verify-frame", "--frame-checker", folder / "missing", source)
        if missing.returncode != 1 or b"frame: inconclusive" not in diagnostics(missing):
            raise AssertionError((compiler, missing))
        wrap = run(compiler, "--verify-wrap", "--verify-overflow", TESTS / "verify/04_wrap_mode.csec")
        if wrap.returncode != 1 or diagnostics(wrap).count(b"may overflow Int") != 3:
            raise AssertionError((compiler, wrap))


def check_frontend_dumps(run, compiler, folder):
    output = folder / "frontend.dump"
    markers = {
        "enum_interfaces": [b"Decl interface A", b"Decl enum State"],
        "expr_front_enum": [b"Decl enum Flag"],
        "global_prefix": [b"Decl prefix !"],
        "function_types": [b"Decl variable answer", b"Decl function identity"],
        "macro_front": [b"Decl macro literalValue"],
        "format_spaces": [b"Decl function main"],
        "expression_summary": [
            b"  Stmt expression Expr assign **= [Expr identifier n] [Expr integer 2]",
            b"  Stmt value power = Expr binary ** [Expr binary ** [Expr integer 2] [Expr integer 3]] [Expr integer 2]",
            b"  Stmt value mixed = Expr binary + [Expr integer 1] [Expr binary * [Expr integer 2] [Expr unary - [Expr integer 3]]]",
            b"  Stmt value v = Expr latex $$ 2 + 3 $$",
            b"  Stmt value info = Expr macro stringify ( x )",
            b"  Stmt value a = Expr coalesce ?? [Expr identifier opt] [Expr coalesce ?? [Expr identifier opt] [Expr integer 42]]",
        ],
    }
    for source in sorted((TESTS / "coverage/positive").glob("*.t")):
        output.unlink(missing_ok=True)
        result = run(compiler, source, output, "ast")
        if result.returncode or not output.exists():
            raise AssertionError((compiler, source, diagnostics(result)))
        lines = output.read_bytes().splitlines()
        if not lines or any(marker not in lines for marker in markers.get(source.stem, [])):
            raise AssertionError((compiler, source, lines[:10]))

    for name, markers in {
        "enum_interfaces": [b"Symbol type A kind=interface", b"Symbol type State kind=enum"],
        "macro_front": [b"Symbol macro literalValue"],
        "global_prefix": [b"Symbol prefix !"],
    }.items():
        source = TESTS / "coverage/positive" / f"{name}.t"
        output.unlink(missing_ok=True)
        result = run(compiler, source, output, "symbols")
        lines = output.read_bytes().splitlines() if output.is_file() else []
        if result.returncode or any(marker not in lines for marker in markers):
            raise AssertionError((compiler, source, lines[:12], diagnostics(result)))

    source = TESTS / "grammar/declarations/metadata.t"
    for _ in range(8):
        output.unlink(missing_ok=True)
        result = run(compiler, source, output, "ast")
        tree = output.read_bytes() if output.is_file() else b""
        if (result.returncode or not tree.startswith(b"Program") or b"Metadata checked " not in tree
                or b"Metadata get " not in tree):
            raise AssertionError((compiler, source, tree[:160], diagnostics(result)))

    source = folder / "invalid_initializer.t"
    source.write_text("def main(): Int { val x = ; return 0; }", encoding="utf8")
    output.unlink(missing_ok=True)
    result = run(compiler, source, output, "ast")
    if result.returncode != 1 or output.exists() or b"Expected expression" not in diagnostics(result):
        raise AssertionError((compiler, source, diagnostics(result)))

    source = TESTS / "coverage/positive/format_spaces.t"
    result = run(compiler, source, output, "tokens")
    expected = {b'S:${42 /* " } */:>4d}', b'S:${"x${42:{>4d}"}', b'S:${42:">4d}'}
    if result.returncode or not expected.issubset(output.read_bytes().splitlines()):
        raise AssertionError((compiler, source, diagnostics(result)))

    source = folder / "operator_tokens.t"
    operators = ["**=", "<<=", ">>=", "&=", "|=", "^=", "??", "<:", "<%", ">:", "\u2295", "\u2a01"]
    source.write_text(" ".join(operators) + " f'(1) f''(2) 'x'", encoding="utf8")
    output.unlink()
    result = run(compiler, source, output, "tokens")
    lines = output.read_bytes().splitlines() if output.is_file() else []
    if (result.returncode or lines[:len(operators)] != [b"O:" + op.encode() for op in operators]
            or lines.count(b"O:'") != 3 or b"C:x" not in lines):
        raise AssertionError((compiler, source, lines, diagnostics(result)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("--require-verifier", action="store_true")
    parser.add_argument("selfhosts", nargs="+", type=Path)
    args = parser.parse_args()
    compilers = [path.resolve(strict=True) for path in [args.native, *args.selfhosts]]
    native = compilers[0]
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        targets = coverage_cases(folder, True)
        coverage = set(targets)
        private = folder / "project/std/tui.csec"
        private.parent.mkdir(parents=True)
        private.write_text('private def tuiCsi(): String = "project"\ndef localLabel(): String = tuiCsi()\n',
                           encoding="utf8")
        aliases = folder / "private_modules.t"
        aliases.write_text('import std.tui\nimport "project/std/tui.csec";\n'
                           'def main(): Int { if (localLabel() != "project" or tuiClear()[0] != 27) { return 1; } '
                           'return 0; }\n', encoding="utf8")
        targets[aliases] = None
        module = ROOT / "lib/std/tui.csec"
        targets[module] = None
        explicit = folder / "explicit_import.t"
        explicit.write_text(f'import "{module.as_posix()}" = ui;\n'
                            'def main(): Int { if (ui.tuiClear()[0] != 27) { return 1; } return 0; }\n', encoding="utf8")
        targets[explicit] = None
        examples = {p for p in (ROOT / "examples").glob("*") if p.suffix in {".csec", ".t"}}
        if not EXAMPLE_OUTPUTS.keys() <= {source.stem for source in examples}:
            raise AssertionError("Missing tensor example")
        targets.update(dict.fromkeys(examples))
        targets[ROOT / "selfhost/option_type_smoke.csec"] = None
        targets.update(dict.fromkeys(ROOT / name for name in SAMPLE_EXITS))
        for name in RUNTIME_ERRORS:
            targets[TESTS / "runtime_negative" / f"{name}.csec"] = None
        for source in native_cases(os.name == "nt"):
            targets[source] = None

        def run(compiler, *options, cwd=folder):
            env = dict(os.environ, TESS_LIB_PATH=compiler_library(compiler), CSEC_CACHE=str(cwd / ".cache"),
                       PATH=str(compiler.parent) + os.pathsep + os.environ["PATH"])
            return subprocess.run([compiler, *options], cwd=cwd, env=env, timeout=180, input=b"", capture_output=True)

        def compare(item):
            source, error = item
            with tempfile.TemporaryDirectory(dir=folder) as work:
                cwd = Path(work)
                output = cwd / "output.ll"
                baseline = None
                syntax_baseline = None
                for compiler in compilers:
                    if source in coverage:
                        expected_error = None if source.stem.startswith(("semantic_", "diagnostics_")) else error
                        parsed = run(compiler, "--syntax-only", source, cwd=cwd)
                        diagnostic = diagnostics(parsed)
                        if parsed.returncode != int(expected_error is not None) or (
                                expected_error and expected_error.encode() not in diagnostic):
                            raise AssertionError((compiler, source, "--syntax-only", parsed.returncode, diagnostic))
                        if syntax_baseline is not None and diagnostic != syntax_baseline:
                            raise AssertionError((compiler, source, "syntax diagnostics differ"))
                        syntax_baseline = diagnostic
                    output.unlink(missing_ok=True)
                    options = ("--emit-ir", source, "-o", output) if compiler == native else (source, output, "llvm")
                    result = run(compiler, *options, cwd=cwd)
                    if result.returncode != int(error is not None) or output.exists() != (error is None):
                        raise AssertionError((compiler, source, result.returncode, diagnostics(result)))
                    if error:
                        observed = diagnostics(result)
                        if error.encode() not in observed:
                            raise AssertionError((compiler, source, error, observed))
                    else:
                        ir = output.read_bytes()
                        if not ir:
                            raise AssertionError((compiler, source, "empty IR"))
                        observed = ir
                        if source not in examples or source.stem in EXAMPLE_OUTPUTS:
                            execution = run(compiler, "--run-ir", output, cwd=cwd)
                            marker = RUNTIME_ERRORS.get(source.stem)
                            expected = SAMPLE_EXITS.get(source.name, int(marker is not None))
                            if execution.returncode != expected or (
                                    marker and marker not in diagnostics(execution)) or (
                                    EXAMPLE_OUTPUTS.get(source.stem, b"") not in execution.stdout):
                                raise AssertionError((compiler, source, execution))
                            observed = (ir, execution.stdout, execution.stderr)
                    if baseline is None:
                        baseline = observed
                    elif baseline != observed:
                        raise AssertionError((compiler, source, "native result differs"))

        with ThreadPoolExecutor(4) as pool:
            list(pool.map(compare, targets.items()))
        for compiler in compilers[1:]:
            check_frontend_dumps(run, compiler, folder)
        for source in (TESTS / "macros/expand").glob("*.t"):
            for compiler in compilers:
                check_expansion(source, run(compiler, "--expand", source))
        for compiler in compilers:
            result = subprocess.run([sys.executable, "-B", TESTS / "batch_isolation.py", "BatchExecution"],
                                    cwd=ROOT, env=dict(os.environ, TESS=str(compiler)), timeout=300, capture_output=True)
            if result.returncode:
                raise AssertionError((compiler, result.stderr.decode(errors="replace")))
        checks = compare_verifier(run, compilers, args.require_verifier)
        if checks:
            compare_verifier_modes(run, compilers, folder)
            print("Frame audit, verification, checker failure and overflow reporting passed")
        print(f"{len(compilers)} drivers passed {len(targets)} additional cases, macro expansion, batch execution and {checks} verifier fixtures each")


if __name__ == "__main__":
    main()
