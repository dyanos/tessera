import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
IDS = [f"{kind}{i:02}{suffix}" for kind in "CT" for i in range(1, 17)
       for suffix in (("a", "b") if i == 16 or (kind == "T" and i == 13) else ("",))]
START = f"get current directory: {ROOT}\n".encode()
PARSED = START + b"Parsing completed successfully.\n"


def check(condition, reason):
    if not condition:
        raise ValueError(reason)


def snapshot():
    files = {}
    for file in HERE.rglob("*"):
        check(not file.is_symlink(), str(file))
        if file.is_file():
            data = file.read_bytes()
            digest = hashlib.sha1(f"blob {len(data)}\0".encode() + data).hexdigest()
            files[str(file.relative_to(ROOT))] = ["100755" if file.stat().st_mode & 0o111 else "100644", digest]
    return files


def reference(sha):
    if sha is None:
        return snapshot()
    check(re.fullmatch("[0-9a-f]{40}", sha), "full test commit SHA required")
    tree = subprocess.check_output(["git", "ls-tree", "-rz", sha + "^{commit}", "--",
                                    HERE.relative_to(ROOT)], cwd=ROOT).decode()
    files = {}
    for row in tree.split("\0")[:-1]:
        meta, path = row.split("\t")
        mode, kind, digest = meta.split()
        check(kind == "blob", path)
        files[path] = [mode, digest]
    return files


def verify(files):
    current = snapshot()
    changed = sorted(p for p in files.keys() | current.keys() if files.get(p) != current.get(p))
    check(not changed, f"test baseline mismatch: {changed}")


def write(file, value):
    file.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf8")


def execute(folder, stage, cmd, limit=60):
    dest = folder / stage
    dest.mkdir()
    record = dict(argv=list(map(str, cmd)), cwd=str(ROOT), timeout=limit)
    write(dest / "command.json", record)
    start = time.monotonic()
    proc = subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, start_new_session=True,
                            env=dict(os.environ, CSEC_CACHE=str(folder / "cache")))
    timed_out = False
    try:
        out, err = proc.communicate(timeout=limit)
    except subprocess.TimeoutExpired:
        timed_out = True
        os.killpg(proc.pid, signal.SIGKILL)
        out, err = proc.communicate()
    record.update(exit=proc.returncode, seconds=time.monotonic() - start, timed_out=timed_out)
    write(dest / "status.json", record)
    (dest / "stdout").write_bytes(out)
    (dest / "stderr").write_bytes(err)
    check(not timed_out, stage + " timeout")
    return proc.returncode, out, err


def success(result, expected=b""):
    code, out, err = result
    check(code == 0 and out == expected and not err, f"exit={code} stdout={out!r} stderr={err!r}")


def diagnostic(case, result, produced):
    code, out, err = result
    text = err.decode()
    check(code == 1 and out in (START, PARSED) and not produced,
          f"exit={code} stdout={out!r} artifacts={produced} stderr={text}")
    location = f"{Path(case['source']).name}:{case['line']}:{case['col']}"
    pattern = r"(?:^|/|\s)" + re.escape(location) + r"(?=[:\s]).*\b" + case["error"] + r"\b"
    check(re.search(pattern, text, re.M) and case.get("detail", "") in text, text)
    check(re.findall(r"\b(?:CE|TM)_[A-Z_]+\b", text) == [case["error"]], text)
    check(not re.search(r"Parsing failed|Lexing failed|Unable to read import|building macro module .* failed", text), text)
    return text


def inspect_ir(case, ir):
    bodies = re.findall(r"^define [^\n]*@_?main\([^\n]*\{(.*?)^\}", ir, re.M | re.S)
    check(bodies, "missing main")
    body = "\n".join(bodies)
    calls = re.findall(r"\b(?:call|invoke|callbr)\b[^\n]*", body)
    for name in case.get("absent", []):
        check(not any(name in call for call in calls), f"runtime call to {name}")
    if not case.get("opt"):
        values = re.findall(r"\bi(?:1|8|16|32|64) (-?\d+|true|false)\b", body)
        for n in case.get("constants", []):
            value = str(n).lower()
            check(value in values, f"missing constant {value}, found {values}")
            values.remove(value)


def run(case, folder, compiler, parse):
    source = shutil.copytree(HERE, folder / "input") / case["source"]
    dest = folder / "output"
    dest.mkdir()
    ir, obj, exe = dest / "main.ll", dest / "main.o", dest / "program"
    if parse:
        success(execute(folder, "parse", [compiler, "--parse-only", source]), PARSED)
        return "parsed"
    opt = "-O" + str(case.get("opt", 0))
    if "error" in case:
        result = execute(folder, "compile", [compiler, "--emit-exe", source, opt, "-o", exe])
        return diagnostic(case, result, any(dest.iterdir()))
    result = execute(folder, "compile", [compiler, "--emit-ir", source, opt, "-o", ir])
    success(result, PARSED + f"Wrote LLVM IR: {ir}\n".encode())
    inspect_ir(case, ir.read_text())
    success(execute(folder, "object", ["llc", "-relocation-model=pic", "-filetype=obj", ir, "-o", obj]))
    runtime = compiler.parent / "libSystem.Native.so"
    success(execute(folder, "link", ["c++", obj, runtime, f"-Wl,-rpath,{runtime.parent}",
                                     "-pthread", "-ldl", "-o", exe]))
    result = execute(folder, "run", [exe, *case.get("args", [])], 10)
    success(result, case.get("out", "").encode())
    return result[1].decode()


def selftest():
    case = dict(source="sample.t", line=2, col=3, error="TM_TYPE")
    good = b"sample.t:2:3: error: TM_TYPE\n"
    diagnostic(case, (1, START, good), False)
    bad = [(1, START, b"Parsing failed"), (1, START, b"building macro module X failed"),
           (1, START, good.replace(b"2:3", b"2:30")), (1, START, b"other." + good),
           (-11, START, good), (1, START + b"99\n", good), (1, START, good.replace(b"TYPE", b"SIZE"))]
    for result in bad:
        try:
            diagnostic(case, result, False)
        except ValueError:
            continue
        raise ValueError(f"false success {result!r}")
    for test in [lambda: diagnostic(case, (1, START, good), True),
                 lambda: success((0, b"120", b""), b"120\n"),
                 lambda: inspect_ir(dict(absent=["fac"]), "define i32 @_main() {\ncall i32 @fac()\n}")]:
        try:
            test()
        except ValueError:
            continue
        raise ValueError("invalid result accepted")
    print("selftest passed")


def main():
    parser = argparse.ArgumentParser()
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--baseline")
    mode.add_argument("--review", action="store_true")
    mode.add_argument("--selftest", action="store_true")
    parser.add_argument("--compiler", type=Path)
    parser.add_argument("--suite", choices=["all", "constexpr", "typed"], default="all")
    parser.add_argument("--ids")
    parser.add_argument("--parse", action="store_true")
    parser.add_argument("--logs", type=Path)
    args = parser.parse_args()
    if args.selftest:
        return selftest()
    check(args.compiler and os.access(args.compiler, os.X_OK), "compiler required")
    if args.review:
        tracked = subprocess.check_output(["git", "ls-tree", "HEAD", "--", HERE.relative_to(ROOT)], cwd=ROOT)
        check(not tracked, "review is only available before the test directory is committed")
    files = reference(args.baseline)
    verify(files)
    cases = json.loads((HERE / "cases.json").read_text())
    check(sorted(c["id"] for c in cases) == IDS, "invalid manifest")
    selected = [i for i in IDS if args.suite == "all" or i.startswith(args.suite[0].upper())]
    if args.ids is not None:
        wanted = []
        for key in args.ids.split(","):
            matches = [i for i in selected if key in (i, i[:3])]
            check(matches and not set(matches).intersection(wanted), f"unknown or duplicate ID {key}")
            wanted.extend(matches)
        selected = wanted
    logs = (args.logs or Path(tempfile.mkdtemp(prefix="tess-meta-"))).resolve()
    check(HERE not in logs.parents and logs != HERE, "logs must be outside test directory")
    logs.mkdir(parents=True, exist_ok=True)
    check(not any(logs.iterdir()), "nonempty log directory")
    print("review" if args.review else "baseline " + args.baseline, logs, flush=True)
    write(logs / "run.json", dict(argv=sys.argv, selected=selected, baseline=args.baseline, files=files))
    results = {}
    try:
        for key in selected:
            case = next(c for c in cases if c["id"] == key)
            folder = logs / key
            folder.mkdir()
            verify(files)
            try:
                actual = run(case, folder, args.compiler.resolve(), args.parse)
                results[key] = dict(expected=case, actual=actual, passed=True)
            except Exception as error:
                results[key] = dict(expected=case, actual=str(error), passed=False)
            write(logs / "results.json", results)
            verify(files)
            print(key, "PASS" if results[key]["passed"] else "FAIL " + results[key]["actual"][:300], flush=True)
    finally:
        verify(files)
    check(list(results) == selected, "execution mismatch")
    passed = sum(r["passed"] for r in results.values())
    print(f"{passed} passed, {len(selected)-passed} failed, 0 unexecuted")
    return int(passed != len(selected))


if __name__ == "__main__":
    sys.exit(main())
