import argparse
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import json
from pathlib import Path
import re
import subprocess
import sys


sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ORIGINAL = HERE.parent / "metaprogramming"
spec = importlib.util.spec_from_file_location("frozen", ORIGINAL / "run.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT).decode()


def inspect(case, path):
    ir = path.read_text()
    ir = ir.replace("@csec_user_main(", "@_main(")
    ir = re.sub(r"add i32 0, (-?\d+)\b", r"i32 \1", ir)
    base.inspect_ir(case, ir)


def run(case, folder, tess, compiler):
    source = (ORIGINAL / case["source"]).relative_to(ROOT)
    dest = folder / "output"
    dest.mkdir()
    ir = dest / "program.ll"
    result = base.execute(folder, "compile", [tess, "--run-ir", compiler, "--", source, ir, "llvm"])
    if "error" in case:
        message = f"{source}:{case['line']}:{case['col']}: {case['error']}"
        if "detail" in case:
            message += " " + case["detail"]
        base.check(result == (1, base.START + (message + "\n").encode(), b"") and not any(dest.iterdir()),
                   f"unexpected diagnostic or artifact {result!r}")
        return message
    base.success(result, base.START)
    inspect(case, ir)
    if case.get("opt"):
        optimized = dest / "optimized.ll"
        base.success(base.execute(folder, "opt", ["opt", "-S", "-O" + str(case["opt"]), ir, "-o", optimized]))
        inspect(case, optimized)
        ir = optimized
    result = base.execute(folder, "run", [tess, "--run-ir", ir, "--", *case.get("args", [])], 10)
    base.success(result, base.START + case["out"].encode())
    return result[1][len(base.START):].decode()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", type=Path, required=True)
    parser.add_argument("--baseline", required=True)
    parser.add_argument("--logs", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--review", action="store_true")
    mode.add_argument("--extra", help="full supplemental test baseline SHA")
    args = parser.parse_args()
    base.check(args.baseline == "851ee0f2b309b5adbd4933575735568870a091fc", "incorrect original baseline")
    reference = base.reference(args.baseline)
    name = Path(__file__).resolve().relative_to(ROOT)
    if args.review:
        base.check(not git("ls-tree", "HEAD", "--", name), "review requires an uncommitted runner")
    else:
        base.check(re.fullmatch("[0-9a-f]{40}", args.extra), "full supplemental SHA required")
    logs = args.logs.resolve()
    logs.mkdir(parents=True, exist_ok=False)
    tess = args.compiler.resolve()
    compiler = logs / "compiler.ll"

    def verify():
        base.verify(reference)
        if args.extra:
            tree = git("ls-tree", "-rz", args.extra + "^{commit}", "--", HERE.relative_to(ROOT))
            extra = {}
            for row in tree.split("\0")[:-1]:
                meta, path = row.split("\t")
                mode, kind, digest = meta.split()
                base.check(kind == "blob", path)
                extra[path] = [mode, digest]
            base.check(str(name) in extra, "missing supplemental runner")
            snapshot = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(snapshot)
            snapshot.HERE = HERE
            snapshot.verify(extra)

    verify()
    cases = json.loads((ORIGINAL / "cases.json").read_text())
    base.check([c["id"] for c in cases] == base.IDS, "invalid frozen cases")
    base.write(logs / "run.json", dict(argv=sys.argv, selected=base.IDS))
    try:
        base.success(base.execute(logs, "bootstrap", [tess, "--emit-ir", "selfhost/src/compiler.csec",
                                                      "-O0", "-o", compiler], 180),
                     base.PARSED + f"Wrote LLVM IR: {compiler}\n".encode())

        def execute(case):
            folder = logs / case["id"]
            folder.mkdir()
            verify()
            try:
                actual = run(case, folder, tess, compiler)
                result = dict(expected=case, actual=actual, passed=True)
            except Exception as e:
                result = dict(expected=case, actual=str(e), passed=False)
            verify()
            print(case["id"], "PASS" if result["passed"] else "FAIL " + result["actual"][:240], flush=True)
            return case["id"], result

        with ThreadPoolExecutor(max_workers=4) as pool:
            results = dict(pool.map(execute, cases))
        base.check(list(results) == base.IDS, "execution mismatch")
        base.write(logs / "results.json", results)
        passed = sum(r["passed"] for r in results.values())
        print(f"{passed} passed, {len(results)-passed} failed, 0 unexecuted")
        return int(passed != len(results))
    finally:
        verify()


if __name__ == "__main__":
    sys.exit(main())
