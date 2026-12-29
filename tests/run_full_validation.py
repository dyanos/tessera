import argparse
import subprocess
import sys
from pathlib import Path

from check_branch_coverage import BACKEND, SOURCES

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("selfhost", type=Path)
    parser.add_argument("--quick", action="store_true", help="grammar index, parity smoke and combinations")
    parser.add_argument("--bootstrap", type=Path, help="directory containing the four bootstrap executables")
    parser.add_argument("--llvm-as", default="llvm-as")
    parser.add_argument("--coverage", type=Path, help="instrumented compiler with its runtime")
    parser.add_argument("--frontend-tests", type=Path, help="instrumented frontend tests, require full frontend branch coverage")
    parser.add_argument("--reports", type=Path, default=ROOT / ".worklog/validation-reports")
    parser.add_argument("--max-missed", type=int)
    parser.add_argument("--require-verifier", action="store_true", help="require successful Z3 fixture execution")
    parser.add_argument("--strict", action="store_true", help="compare bootstrap diagnostics, IR and execution with native")
    args = parser.parse_args()
    if args.quick and (args.strict or args.require_verifier):
        parser.error("--strict and --require-verifier require the full suite")
    if args.strict and not args.bootstrap:
        parser.error("--strict requires --bootstrap")
    if args.max_missed is not None and not args.coverage:
        parser.error("--max-missed requires --coverage")
    if args.frontend_tests and not args.coverage:
        parser.error("--frontend-tests requires --coverage")
    pair = [args.native.resolve(strict=True), args.selfhost.resolve(strict=True)]
    reports = args.reports.resolve()
    failures = []

    def run(script, *options):
        print("Running", script, *options, flush=True)
        result = subprocess.run([sys.executable, "-B", ROOT / "tests" / script, *options], cwd=ROOT)
        if result.returncode:
            failures.append(script)
        return not result.returncode

    run("check_grammar_coverage.py")
    run("check_selfhost_sources.py", *pair)
    if args.coverage:
        reports.mkdir(exist_ok=True, parents=True)
        profile = reports / "coverage.profdata"
        binary = args.coverage.resolve(strict=True)
        units = ["--frontend-tests", args.frontend_tests.resolve(strict=True)] if args.frontend_tests else []
        if run("collect_branch_coverage.py", binary, profile, "--emit-ir", "--extended", *units):
            if units:
                run("check_branch_coverage.py", binary, profile, "--report", reports / "frontend.json",
                    "--max-missed", "0")
            limit = [] if args.max_missed is None else ["--max-missed", str(args.max_missed)]
            run("check_branch_coverage.py", binary, profile, "--report", reports / "branches.json",
                "--sources", *SOURCES, *BACKEND, *limit)
    stages = []
    if args.bootstrap:
        for stage in range(1, 5):
            compiler = args.bootstrap.resolve() / (f"stage{stage}.exe" if sys.platform == "win32" else f"stage{stage}")
            stages.append(compiler)
            compare = ["--compare", reports / "stage1.json"] if stage > 1 else []
            report = reports / f"stage{stage}.json"
            options = ["--differential", "--diagnostics", "--compare-ir"] if args.strict else []
            run("run_bootstrap_parity.py", compiler, "--native", pair[0], "--llvm-as", args.llvm_as,
                "--report", report, *compare, *options)
            if report.exists():
                run("summarize_bootstrap.py", report, "--output", report.with_suffix(".md"))
    run("run_selfhost_parity.py", *pair, *([] if args.quick else ["--all", "--cli"]))
    run("generate_grammar_cases.py", *pair, *([] if args.quick else ["--all"]))
    if not args.quick:
        run("run_extended_parity.py", *pair, *stages, *(["--require-verifier"] if args.require_verifier else []))
        run("run_declaration_parity.py", *pair)
        run("run_differential_tests.py", *pair, "--all")
        if args.strict:
            for compiler in stages:
                run("run_selfhost_parity.py", pair[0], compiler, "--static" if compiler == stages[-1] else "--cli")
            final_pair = [pair[0], stages[-1]]
            run("generate_grammar_cases.py", *final_pair, "--all")
            run("run_declaration_parity.py", *final_pair)
            run("run_differential_tests.py", *final_pair, "--all", "--all-aot")
    if failures:
        raise SystemExit("Failed checks: " + ", ".join(failures))


if __name__ == "__main__":
    main()
