import argparse
import json
import re
import subprocess
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ("lexer parser Expression Statement Declaration macro_parser "
           "macro_expander macro_proc LatexMathEqParser").split()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--llvm-cov", default="llvm-cov")
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--max-missed", type=int)
    parser.add_argument("--sources", nargs="+", default=SOURCES)
    args = parser.parse_args()
    cmd = [args.llvm_cov, "show", args.binary, "-instr-profile=" + str(args.profile),
           "-show-branches=count", "-use-color=false"]
    missing = []
    counts = Counter()
    export = [args.llvm_cov, "export", args.binary, "-instr-profile=" + str(args.profile),
              "-summary-only", "-sources", *(ROOT / "src" / (name + ".cpp") for name in args.sources)]
    files = json.loads(subprocess.check_output(export))["data"][0]["files"]
    summaries = {Path(f["filename"]).stem: f["summary"]["branches"] for f in files}
    total = sum(summaries[name]["count"] for name in args.sources)
    for source in args.sources:
        path = ROOT / "src" / (source + ".cpp")
        text = subprocess.check_output([*cmd, path]).decode(errors="replace")
        lines = path.read_text(encoding="utf-8-sig").splitlines()
        counts[source] = summaries[source]["notcovered"]
        matches = re.findall(r"Branch \((\d+):(\d+)\): \[([^\]]+)\]", text)
        if not matches:
            raise SystemExit(f"No branch coverage for {source}")
        for line, column, outcomes in matches:
            unvisited = outcomes.count(": 0") == 2
            for outcome in outcomes.split(", "):
                if outcome == "Folded":
                    continue
                direction, count = outcome.split(": ")
                if count != "0":
                    continue
                n = int(line)
                missing.append(dict(file=path.name, line=n, column=int(column), unvisited=unvisited,
                                    direction=direction, source=lines[n-1].strip()))
    missed = sum(counts.values())
    print(dict(counts))
    print("Unevaluated condition entries including instantiations:", sum(m["unvisited"] for m in missing))
    print(f"Covered {total-missed}/{total} ({1-missed/total:.2%}), missed {missed}")
    args.report.parent.mkdir(exist_ok=True, parents=True)
    args.report.write_text(json.dumps(missing, indent=2, ensure_ascii=False), encoding="utf8")
    if args.max_missed is not None and missed > args.max_missed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
