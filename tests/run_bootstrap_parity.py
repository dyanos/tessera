import argparse
import hashlib
import json
import os
import subprocess
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from run_selfhost_parity import ROOT, TESTS, diagnostics, grammar_cases
from run_differential_tests import NETWORK, expectations


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("stage", type=Path)
    parser.add_argument("--native", type=Path, required=True)
    parser.add_argument("--llvm-as", default="llvm-as")
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--compare", type=Path)
    parser.add_argument("--execute", action="store_true", help="also check positive exit codes except the network fixture")
    parser.add_argument("--diagnostics", action="store_true", help="require matching native errors, including locations")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--timeout", type=int, default=90)
    args = parser.parse_args()
    stage = args.stage.resolve(strict=True)
    native = args.native.resolve(strict=True)
    cases = grammar_cases()
    expected = {name.removeprefix("tests/"): code for name, code in expectations().items()
                if Path(name).name != NETWORK} if args.execute else {}
    env = dict(os.environ, PATH=str(native.parent) + os.pathsep + os.environ["PATH"],
               CSEC_LIB_PATH=str(ROOT / "lib"))

    def check(name):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "stage.ll"
            def run(*cmd):
                return subprocess.run(cmd, cwd=tmp, env=dict(env, CSEC_CACHE=tmp),
                                      capture_output=True, input=b"", timeout=args.timeout)
            def result(status, process, digest=None):
                message = (process.stderr or process.stdout).decode(errors="replace").replace(tmp, "<tmp>")
                return dict(status=status, code=process.returncode, detail=message[:300], ir=digest)
            try:
                mode = "ast" if name.endswith(".parse.t") else "llvm"
                p = run(stage, TESTS / name, output, mode)
                if p.returncode in (-1, 4294967295):
                    return result("nonstandard_exit", p)
                if p.returncode not in (0, 1):
                    return result("abnormal_exit", p)
                if p.returncode:
                    if b"selfhost does not support" in p.stdout:
                        return result("unsupported", p)
                    if cases[name] and not output.exists() and (p.stderr or p.stdout):
                        if args.diagnostics:
                            reference = run(native, "--emit-ir", TESTS / name, "-o", Path(tmp) / "reference.ll")
                            if reference.returncode != 1 or diagnostics(reference) != diagnostics(p):
                                mismatch = result("diagnostic_mismatch", p)
                                mismatch["expected"] = diagnostics(reference).decode(errors="replace")[:300]
                                return mismatch
                        return result("rejected", p)
                    return result("unexpected_failure", p)
                if cases[name]:
                    return result("invalid_accepted", p)
                if not output.is_file() or not output.stat().st_size:
                    return result("no_artifact", p)
                digest = hashlib.sha256(output.read_bytes()).hexdigest()
                if mode == "ast":
                    return result("parsed", p, digest)
                verified = run(args.llvm_as, output, "-o", os.devnull)
                if verified.returncode:
                    return result("invalid_ir", verified, digest)
                if name.startswith("grammar/") or name in expected:
                    executed = run(native, "--run-ir", output)
                    code = executed.returncode
                    ok = code == 0 if name not in expected else (
                        code >= 0 and not 0x80000000 <= code < 0xff000000 and code % 256 == expected[name])
                    row = result("executed" if ok else "runtime_failure", executed, digest)
                    row["expected_exit"] = expected.get(name, 0)
                    return row
                return result("verified_ir", p, digest)
            except subprocess.TimeoutExpired as error:
                return dict(status="timeout", detail=str(error.cmd[0]), ir=None, code=None)

    names = sorted(cases)
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = dict(zip(names, pool.map(check, names)))
    counts = Counter(row["status"] for row in rows.values())
    print(stage.name, len(rows), dict(counts))
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(rows, indent=2), encoding="utf8")
    failures = set(counts) - {"parsed", "verified_ir", "executed", "rejected"}
    if args.compare:
        baseline = json.loads(args.compare.read_text(encoding="utf8"))
        def key(row):
            return tuple(row.get(k) for k in ("status", "code", "ir"))
        changed = [n for n in rows.keys() | baseline.keys() if key(rows.get(n, {})) != key(baseline.get(n, {}))]
        print("Stage differences", len(changed), sorted(changed)[:10])
        if changed:
            failures.add("stage_difference")
    raise SystemExit(int(bool(failures)))


if __name__ == "__main__":
    main()
