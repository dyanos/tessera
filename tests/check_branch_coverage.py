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
    args = parser.parse_args()
    cmd = [args.llvm_cov, "show", args.binary, "-instr-profile=" + str(args.profile),
           "-show-branches=count", "-use-color=false"]
    missing = []
    counts = Counter()
    total = 0
    for source in SOURCES:
        path = ROOT / "src" / (source + ".cpp")
        text = subprocess.check_output([*cmd, path]).decode(errors="replace")
        lines = path.read_text(encoding="utf-8-sig").splitlines()
        counts[source] = 0
        matches = re.findall(r"Branch \((\d+):(\d+)\): \[([^\]]+)\]", text)
        if not matches:
            raise SystemExit(f"No branch coverage for {source}")
        for line, column, outcomes in matches:
            unvisited = outcomes.count(": 0") == 2
            for outcome in outcomes.split(", "):
                if outcome == "Folded":
                    continue
                direction, count = outcome.split(": ")
                total += 1
                if count != "0":
                    continue
                counts[source] += 1
                n = int(line)
                missing.append(dict(file=path.name, line=n, column=int(column), unvisited=unvisited,
                                    direction=direction, source=lines[n-1].strip()))
    print(dict(counts))
    print("Missed outcomes at unevaluated conditions:", sum(m["unvisited"] for m in missing))
    print(f"Covered {total-len(missing)}/{total} ({1-len(missing)/total:.2%}), missed {len(missing)}")
    args.report.parent.mkdir(exist_ok=True, parents=True)
    args.report.write_text(json.dumps(missing, indent=2, ensure_ascii=False), encoding="utf8")
    if args.max_missed is not None and len(missing) > args.max_missed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
