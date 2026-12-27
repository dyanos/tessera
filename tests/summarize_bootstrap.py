import argparse
import json
import re
from collections import Counter, defaultdict
from pathlib import Path

PASS = {"executed", "rejected", "verified_ir", "parsed"}


def category(row):
    status = row["status"]
    message = row["detail"]
    if status == "invalid_ir":
        error = message.partition("error: ")[2].splitlines()
        if not error:
            return "IR verifier / inspect diagnostic"
        if "use of undefined value '%" in error[0]:
            return "IR verifier / undefined local value"
        if "use of undefined value '@" in error[0]:
            return "IR verifier / undefined global or function"
        return "IR verifier / " + re.sub(r"'[^']*'", "'…'", error[0])
    if status == "unexpected_failure":
        return "Compilation / " + (message.split(":", 1)[0][:60] or "no diagnostic")
    return {
        "invalid_accepted": "Invalid input accepted",
        "runtime_failure": "Unexpected execution result",
        "unsupported": "Explicitly unsupported",
        "diagnostic_mismatch": "Different diagnostic",
        "reference_failure": "Native reference failed to compile",
        "unstable_reference": "Native output changed between runs",
        "execution_mismatch": "Execution differs / " + ", ".join(row.get("differences", [])),
        "ir_mismatch": "Native IR differs",
        "validation_error": "Validation harness error",
        "timeout": "Timeout",
    }.get(status, status)


def original_scope(rows):
    projected = {}
    for name, row in rows.items():
        status = row.get("scope_status", row["status"])
        if status == "diagnostic_mismatch":
            status = "rejected"
        if status in {"executed", "runtime_failure"} and not name.startswith("grammar/"):
            status = "verified_ir"
        projected[name] = dict(row, status=status)
    return projected


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("report", type=Path)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--original-scope", action="store_true",
                        help="compare using the original rejection, IR and grammar execution criteria")
    args = parser.parse_args()
    rows = json.loads(args.report.read_text(encoding="utf8"))
    old = json.loads(args.baseline.read_text(encoding="utf8")) if args.baseline else {}
    if args.original_scope:
        rows, old = original_scope(rows), original_scope(old)
    missing = sorted(old.keys() - rows.keys())
    groups = defaultdict(list)
    regressions = []
    resolved = []
    for name, row in sorted(rows.items()):
        previous = old.get(name)
        if row["status"] not in PASS:
            groups[category(row)].append(name)
            if args.baseline and (previous is None or previous["status"] in PASS):
                regressions.append(name)
        elif previous and previous["status"] not in PASS:
            resolved.append(name)
    counts = Counter(row["status"] for row in rows.values())
    failed = sum(map(len, groups.values()))
    print(f"{len(rows)} inputs, {failed} failures")
    title = "Original bootstrap checks" if args.original_scope else "Compiler validation"
    lines = [f"# {title}", "", f"{len(rows)} inputs, {failed} failures.", "",
             "| Outcome | Inputs |", "|---|---:|"]
    lines.extend(f"| {status} | {n} |" for status, n in sorted(counts.items()))
    if not args.original_scope:
        for key, title in (("same_ir", "IR comparisons"), ("differences", "Execution comparisons")):
            compared = [row for row in rows.values() if key in row]
            if compared:
                differences = sum(not row[key] if key == "same_ir" else bool(row[key]) for row in compared)
                lines.extend(["", f"{title} — {len(compared)} checked, {differences} different."])
    if args.baseline:
        print(f"Resolved {len(resolved)}, new failures {len(regressions)}, missing {len(missing)}")
        for title, names in (("Resolved", resolved), ("New failures", regressions), ("Missing", missing)):
            lines.extend(["", f"## {title} ({len(names)})", ""])
            lines.extend(f"- `{name}`" for name in names)
    lines.extend(["", "## Failures by observed symptom", ""])
    for group, names in sorted(groups.items()):
        lines.extend([f"### {group} ({len(names)})", ""])
        for name in names:
            row = rows[name]
            detail = ""
            if row.get("output_error") and not args.original_scope:
                detail = f" — {row['output_error']}"
            elif row["status"] == "runtime_failure" and "expected_exit" in row:
                detail = f" (expected {row['expected_exit']}, got {row['code']})"
            elif row["status"] in {"execution_mismatch", "unstable_reference"}:
                detail = f" — {', '.join(row['differences'])} (native {row['native_code']}, stage {row['code']})"
            elif row["status"] == "invalid_ir":
                error = row["detail"].partition("error: ")[2].splitlines()
                if error:
                    detail = f" — {error[0]}"
            lines.append(f"- `{name}`{detail}")
        lines.append("")
    args.output.parent.mkdir(exist_ok=True, parents=True)
    args.output.write_text("\n".join(lines), encoding="utf8")
    raise SystemExit(int(bool(regressions or missing or not rows)))


if __name__ == "__main__":
    main()
