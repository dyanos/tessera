import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("selfhost", type=Path)
    parser.add_argument("--quick", action="store_true", help="grammar index, parity smoke and combinations")
    parser.add_argument("--bootstrap", type=Path, help="directory containing stage1.exe through stage4.exe")
    parser.add_argument("--llvm-as", default="llvm-as")
    parser.add_argument("--coverage", type=Path, help="instrumented compiler with its runtime")
    parser.add_argument("--reports", type=Path, default=ROOT / ".worklog/validation-reports")
    parser.add_argument("--max-missed", type=int)
    parser.add_argument("--strict", action="store_true", help="compare native diagnostics and execute positive bootstrap IR")
    args = parser.parse_args()
    if args.max_missed is not None and not args.coverage:
        parser.error("--max-missed requires --coverage")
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
    if args.coverage:
        reports.mkdir(exist_ok=True, parents=True)
        profile = reports / "coverage.profdata"
        binary = args.coverage.resolve(strict=True)
        if run("collect_branch_coverage.py", binary, profile, "--emit-ir", "--extended"):
            limit = [] if args.max_missed is None else ["--max-missed", str(args.max_missed)]
            run("check_branch_coverage.py", binary, profile, "--report", reports / "branches.json", *limit)
            run("check_branch_coverage.py", binary, profile, "--report", reports / "backend.json",
                "--sources", "type_checker", "codegen", "BlockNode", "BinaryExpressionNode", "FunctionCallNode")
    if args.bootstrap:
        for stage in range(1, 5):
            compiler = args.bootstrap.resolve() / f"stage{stage}.exe"
            compare = ["--compare", reports / "stage2.json"] if stage >= 3 else []
            report = reports / f"stage{stage}.json"
            options = ["--execute", "--diagnostics"] if args.strict else []
            run("run_bootstrap_parity.py", compiler, "--native", pair[0], "--llvm-as", args.llvm_as,
                "--report", report, *compare, *options)
            if report.exists():
                run("summarize_bootstrap.py", report, "--output", report.with_suffix(".md"))
    run("run_selfhost_parity.py", *pair, *([] if args.quick else ["--all", "--cli"]))
    run("generate_grammar_cases.py", *pair, *([] if args.quick else ["--all"]))
    if not args.quick:
        run("run_declaration_parity.py", *pair)
        run("run_differential_tests.py", *pair, "--all")
    if failures:
        raise SystemExit("Failed checks: " + ", ".join(failures))


if __name__ == "__main__":
    main()
