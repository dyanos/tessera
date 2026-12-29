import argparse
import json
import re
import subprocess
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ("lexer number_literal identifier_utf8 interpolation parser Expression Statement Declaration macro_parser "
           "macro_expander macro_proc LatexMathEqParser").split()


BACKEND = ("type_checker", "ownership_flow", "codegen", "BlockNode", "BinaryExpressionNode", "FunctionCallNode", "call_builtins", "call_resolution", "call_platform",
           "IfStatementNode", "MatchExpressionNode", "ReturnStatementNode")


def source_path(name):
    return ROOT / "src" / (name + (".h" if name in {"number_literal", "identifier_utf8", "interpolation", "ownership_flow"} else ".cpp"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--llvm-cov", default="llvm-cov")
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--max-missed", type=int)
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument("--sources", nargs="+", default=SOURCES)
    scope.add_argument("--include-backend", action="store_true", help="check all tracked front-end and backend sources")
    args = parser.parse_args()
    if args.include_backend:
        args.sources = [*SOURCES, *BACKEND]
    if len(args.sources) != len(set(args.sources)):
        parser.error("Each source may be specified only once")
    cmd = [args.llvm_cov, "show", args.binary, "-instr-profile=" + str(args.profile),
           "-show-branches=count", "-show-instantiations=false", "-use-color=false"]
    missing = []
    counts = Counter()
    export = [args.llvm_cov, "export", args.binary, "-instr-profile=" + str(args.profile),
              "-summary-only", "-sources", *(source_path(name) for name in args.sources)]
    files = json.loads(subprocess.check_output(export))["data"][0]["files"]
    summaries = {Path(f["filename"]).stem: f["summary"]["branches"] for f in files}
    absent = set(args.sources) - summaries.keys()
    if absent:
        raise SystemExit(f"Sources missing from coverage data: {sorted(absent)}")
    total = sum(summaries[name]["count"] for name in args.sources)
    for source in args.sources:
        path = source_path(source)
        text = subprocess.check_output([*cmd, path]).decode(errors="replace")
        lines = path.read_text(encoding="utf-8-sig").splitlines()
        counts[source] = summaries[source]["notcovered"]
        matches = re.findall(r"Branch \((\d+):(\d+)\): \[([^\]]+)\]", text)
        if not matches:
            raise SystemExit(f"No branch coverage for {source}")
        positions = Counter((line, column) for line, column, _ in matches)
        for line, column, outcomes in matches:
            active = [part for part in outcomes.split(", ") if part != "Folded"]
            unvisited = all(part.endswith(": 0") for part in active)
            if positions[line, column] > 1:
                review = "shared_location"
            elif unvisited:
                review = "condition_not_observed"
            else:
                review = "outcome_not_observed"
            for outcome in active:
                direction, count = outcome.split(": ")
                if count != "0":
                    continue
                n = int(line)
                missing.append(dict(file=path.name, line=n, column=int(column), unvisited=unvisited,
                                    direction=direction, source=lines[n-1].strip(), review=review))
    missed = sum(counts.values())
    print(dict(counts))
    review_counts = Counter(m["review"] for m in missing)
    print("Review entries (locations can repeat):", dict(review_counts))
    print(f"Covered {total-missed}/{total} ({1-missed/total:.2%}), missed {missed}")
    args.report.parent.mkdir(exist_ok=True, parents=True)
    args.report.write_text(json.dumps(missing, indent=2, ensure_ascii=False), encoding="utf8")
    review_path = args.report.with_suffix(".summary.json")
    summary = dict(branches=total, covered=total-missed, missed=missed,
                   files=summaries, review_entries=review_counts)
    review_path.write_text(json.dumps(summary, indent=2), encoding="utf8")
    if args.max_missed is not None and missed > args.max_missed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
