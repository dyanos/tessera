import argparse
import hashlib
import json
import os
import platform
import shutil
import socket
import subprocess
import tempfile
import time
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from pathlib import Path

from metaprogramming.run import inspect_ir
from run_selfhost_parity import META_CASES, ROOT, TESTS, compiler_library, diagnostics, grammar_cases, rejection_error
from run_differential_tests import EXEMPT, NETWORK, expectations, respond


LOCAL_HTTP = "stdlib/positive/26_http_openai_local.csec"
SHARED_CASES = {LOCAL_HTTP, "stdlib/positive/10_shared_memory.csec", "stdlib/positive/11_mail.csec",
                "selfhost_concurrency/08_ipc.csec"}


def additional_expectations(cases):
    codes = {
        "async/positive/01_async_await_chain.csec": 42,
        "async/positive/02_borrow_ended_before_await.csec": 0,
        "strict_ownership/positive/01_move_with_arrow.csec": 1,
        "strict_ownership/positive/02_primitives_are_copy.csec": 7,
        "strict_ownership/positive/03_borrow_ok.csec": 0,
        "strict_ownership/positive/04_diverging_branch_move.csec": 1,
        "strict_ownership/positive/05_while_diverging_body.csec": 1,
        "strict_ownership/positive/06_free_consumes_box.csec": 0,
        "strict_ownership/positive/07_tensor_move_is_accepted.csec": 0,
        "strict_ownership/positive/08_free_array_is_accepted.csec": 0,
        "strict_ownership/positive/09_scoped_borrow_ends.csec": 0,
    }
    for path in (TESTS / "expected_results.txt", TESTS / f"expected_results.{platform.system()}.txt"):
        if path.is_file():
            for line in path.read_text(encoding="utf8").splitlines():
                if line.startswith(("tests/semantic_positive/", "tests/selfhost_concurrency/", "tests/stdlib/positive/")):
                    name, compile_code, exit_code = line.split()
                    if compile_code != "0":
                        raise ValueError(f"Expected successful compilation: {line}")
                    codes[name.removeprefix("tests/")] = int(exit_code)
    for name in cases:
        if name.startswith(("macros/positive/", "microthread/positive/", "regressions/positive/")):
            codes[name] = 0
    outputs = {}
    arguments = {}
    for case in META_CASES.values():
        if "out" in case:
            name = "metaprogramming/" + case["source"]
            outputs[name] = case["out"].encode()
            if case.get("args"):
                arguments[name] = ["--", *case["args"]]
            codes[name] = 0
    for index in range(4, 9):
        name = f"metaprogramming_extra/inference/I{index:02}.t"
        codes[name] = 0
        outputs[name] = b"7\n"
    return codes, outputs, arguments


def prepare_inputs(name, source, cwd):
    if name.startswith("stdlib/positive/"):
        text = source.read_text(encoding="utf8")
        for folder in ("data", "fixtures"):
            path = Path("tests/stdlib") / folder
            if path.as_posix() + "/" in text:
                shutil.copytree(ROOT / path, cwd / path, ignore=shutil.ignore_patterns("*.tmp.*", "__pycache__"))
    if name in {"selfhost_concurrency/09_string_bytes_io.csec", "stdlib/positive/12_io_string_bytes.csec",
                "stdlib/positive/41_file.csec"}:
        target = cwd / "tests" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    if name.startswith("macros/positive/serde"):
        return ["--", source.stem + ".bin"]
    return []


@contextmanager
def exclusive_fixture(name, timeout):
    if name not in SHARED_CASES:
        yield
        return
    deadline = time.monotonic() + timeout
    with (Path(tempfile.gettempdir()) / "tessera-bootstrap-fixtures.lock").open("a+b") as lock:
        if os.name == "nt":
            import msvcrt
            lock.seek(0)
            def acquire():
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            def acquire():
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        while True:
            try:
                acquire()
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise TimeoutError(f"fixture lock unavailable for {name}")
                time.sleep(0.2)
        yield


def streams(process, directory):
    out = process.stdout
    prefix = b"get current directory: " + os.fsencode(directory)
    for ending in (b"\r\n", b"\n"):
        if out.startswith(prefix + ending):
            out = out[len(prefix + ending):]
            break
    return process.returncode, out, process.stderr


def output_checks(name, execution):
    _, stdout, stderr = execution
    if name.startswith("positive/11_tensor/") and "tests/" + name in EXEMPT and b"Tensor error:" not in stdout + stderr:
        return "missing tensor error"
    if Path(name).name == NETWORK and b"200 OK" not in stdout:
        return "missing loopback HTTP response"
    if Path(name).name == "140_system_style_builtins.csec" and stdout.splitlines() != [b"value=42", b"hello world"]:
        return "unexpected console or file result"
    return None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("stage", type=Path)
    parser.add_argument("--native", type=Path, required=True)
    parser.add_argument("--llvm-as", default="llvm-as")
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--compare", type=Path)
    parser.add_argument("--execute", action="store_true", help="also check positive exit codes except the network fixture")
    parser.add_argument("--diagnostics", action="store_true", help="require matching native errors, including locations")
    parser.add_argument("--differential", action="store_true",
                        help="include --execute, loopback HTTP and native exit/stdout/stderr comparisons")
    parser.add_argument("--compare-ir", action="store_true", help="require byte-identical native LLVM IR")
    parser.add_argument("--case", action="append", help="restrict to a tests-relative path, repeatable")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--timeout", type=int, default=90)
    args = parser.parse_args()
    stage = args.stage.resolve(strict=True)
    native = args.native.resolve(strict=True)
    cases = grammar_cases()
    if args.case:
        unknown = set(args.case) - cases.keys()
        if unknown:
            parser.error(f"unknown cases: {sorted(unknown)}")
        cases = {name: cases[name] for name in args.case}
    expected = {name.removeprefix("tests/"): code for name, code in expectations().items()
                if args.differential or Path(name).name != NETWORK} if args.execute or args.differential else {}
    outputs, inputs = {}, {}
    if args.differential:
        extra, outputs, inputs = additional_expectations(cases)
        expected.update(extra)
    env = dict(os.environ, CSEC_LIB_PATH=str(ROOT / "lib"))

    def check(name):
        with tempfile.TemporaryDirectory() as temporary:
            tmp = os.path.realpath(temporary)
            output = Path(tmp) / "stage.ll"
            reference = Path(tmp) / "reference.ll"
            source = TESTS / name
            timeout = max(300, args.timeout) if name == LOCAL_HTTP else args.timeout

            def run(*cmd, directory=tmp):
                compiler = stage if cmd[0] == stage else native
                process_env = dict(env, TESS_LIB_PATH=compiler_library(compiler), CSEC_CACHE=str(directory),
                                   PATH=str(compiler.parent) + os.pathsep + env["PATH"])
                return subprocess.run(cmd, cwd=directory, env=process_env,
                                      capture_output=True, input=b"", timeout=timeout)

            def result(status, process, digest=None):
                message = (process.stderr or process.stdout).decode(errors="replace").replace(tmp, "<tmp>")
                return dict(status=status, code=process.returncode, detail=message[:300], ir=digest)

            def execute(ir, label):
                cwd = Path(tmp) / label
                cwd.mkdir()
                runner = stage if ir == output else native
                if source.name != NETWORK:
                    arguments = prepare_inputs(name, source, cwd) + inputs.get(name, [])
                    with exclusive_fixture(name, timeout):
                        process = run(runner, "--run-ir", ir, *arguments, directory=cwd)
                else:
                    with socket.socket() as server, ThreadPoolExecutor(1) as pool:
                        server.bind(("127.0.0.1", 0))
                        server.listen()
                        server.settimeout(min(10, args.timeout))
                        address = 'tcpConnect("127.0.0.1", 80)'
                        text = source.read_text(encoding="utf8")
                        if text.count(address) != 1:
                            raise ValueError("unexpected network fixture")
                        local = cwd / NETWORK
                        local.write_text(text.replace(address, f'tcpConnect("127.0.0.1", {server.getsockname()[1]})'),
                                         encoding="utf8")
                        adapted = cwd / "loopback.ll"
                        build = run(stage, local, adapted, "llvm", directory=cwd) if ir == output else run(
                            native, "--emit-ir", local, "-o", adapted, directory=cwd)
                        if build.returncode or not adapted.is_file() or run(args.llvm_as, adapted, "-o", os.devnull).returncode:
                            raise ValueError(f"{label} failed to build the loopback fixture")
                        response = pool.submit(respond, server)
                        process = run(runner, "--run-ir", adapted, directory=cwd)
                        response.result()
                return process, streams(process, cwd)

            try:
                mode = "ast" if name.endswith(".parse.t") else "llvm"
                p = run(stage, source, output, mode)
                if p.returncode in (-1, 4294967295):
                    return result("nonstandard_exit", p)
                if p.returncode not in (0, 1):
                    return result("abnormal_exit", p)
                if p.returncode:
                    if b"selfhost does not support" in p.stdout:
                        return result("unsupported", p)
                    if cases[name] and not output.exists() and (p.stderr or p.stdout):
                        if args.diagnostics:
                            diagnostic = run(native, "--emit-ir", source, "-o", reference)
                            problem = rejection_error(name, diagnostics(p))
                            if problem:
                                return dict(result("diagnostic_mismatch", p), expected=problem)
                            if diagnostic.returncode != 1 or reference.exists() or diagnostics(diagnostic) != diagnostics(p):
                                mismatch = result("diagnostic_mismatch", p)
                                mismatch["expected"] = diagnostics(diagnostic).decode(errors="replace")[:300]
                                return mismatch
                        return result("rejected", p)
                    return result("unexpected_failure", p)
                if cases[name]:
                    return result("invalid_accepted", p)
                if not output.is_file() or not output.stat().st_size:
                    return result("no_artifact", p)
                digest = hashlib.sha256(output.read_bytes()).hexdigest()
                if mode == "ast":
                    for compiler in (native, stage):
                        syntax = run(compiler, "--syntax-only", source)
                        if syntax.returncode:
                            return result("syntax_failure", syntax)
                    tree = output.read_text(encoding="utf8")
                    if not tree.startswith("Program\n"):
                        return result("invalid_ast", p, digest)
                    if name == "grammar/lexical/member_after_number.parse.t":
                        for target in ("42 . foo", "1 . e", "1 . f"):
                            if f"Expr call target={target} argc=0" not in tree:
                                return result("invalid_ast", p, digest)
                    return result("parsed", p, digest)
                if name in META_CASES:
                    inspect_ir(META_CASES[name], output.read_text(encoding="utf8"))
                verified = run(args.llvm_as, output, "-o", os.devnull)
                if verified.returncode:
                    return result("invalid_ir", verified, digest)
                should_run = name.startswith("grammar/") or name in expected
                row = result("verified_ir", p, digest)
                if args.differential and not should_run:
                    row.update(status="validation_error", detail="No runtime expectation configured")
                    return row
                if should_run:
                    if args.differential:
                        executed, actual = execute(output, "stage-run")
                    else:
                        executed = run(native, "--run-ir", output)
                    code = executed.returncode
                    recorded = name.startswith(("positive/", "semantic_positive/", "selfhost_concurrency/", "stdlib/positive/"))
                    observed = code % 256 if recorded else code
                    ok = code >= 0 and not 0x80000000 <= code < 0xff000000 and observed == expected.get(name, 0)
                    row = result("executed" if ok else "runtime_failure", executed, digest)
                    row["expected_exit"] = expected.get(name, 0)
                if args.compare_ir or (args.differential and should_run):
                    row["scope_status"] = row["status"]
                    build = run(native, "--emit-ir", source, "-o", reference)
                    if build.returncode or not reference.is_file() or not reference.stat().st_size:
                        row["reference_error"] = result("reference_failure", build)["detail"]
                        if row["status"] != "runtime_failure":
                            row["status"] = "reference_failure"
                        return row
                    if args.compare_ir:
                        data = reference.read_bytes()
                        row["native_ir"] = hashlib.sha256(data).hexdigest()
                        row["same_ir"] = output.read_bytes() == data
                    if args.differential and should_run:
                        _, target = execute(reference, "native-run")
                        row["native_code"] = target[0]
                        row["differences"] = [field for field, a, b in zip(("exit", "stdout", "stderr"), actual, target)
                                              if a != b]
                        for index, key in enumerate(("stdout", "stderr"), 1):
                            row[key] = hashlib.sha256(actual[index]).hexdigest()
                            row["native_" + key] = hashlib.sha256(target[index]).hexdigest()
                            if actual[index] != target[index]:
                                row[key + "_sample"] = [repr(value[index][:160]) for value in (actual, target)]
                        problem = output_checks(name, actual)
                        if name in outputs and actual[1].replace(b"\r\n", b"\n") != outputs[name]:
                            problem = f"expected stdout {outputs[name]!r}, got {actual[1][:160]!r}"
                        if problem:
                            row.update(status="runtime_failure", output_error=problem)
                        elif row["differences"]:
                            _, repeated = execute(reference, "native-repeat")
                            if target != repeated:
                                row["unstable_reference"] = True
                            if ok:
                                row["status"] = "unstable_reference" if target != repeated else "execution_mismatch"
                    if row.get("same_ir") is False and row["status"] in {"executed", "verified_ir"}:
                        row["status"] = "ir_mismatch"
                return row
            except subprocess.TimeoutExpired as error:
                return dict(status="timeout", detail=str(error.cmd[0]), ir=None, code=None)
            except (ValueError, OSError) as error:
                return dict(status="validation_error", detail=str(error), ir=None, code=None)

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
            return tuple(row.get(k) for k in ("status", "code", "ir", "stdout", "stderr"))
        changed = [n for n in rows.keys() | baseline.keys() if key(rows.get(n, {})) != key(baseline.get(n, {}))]
        print("Stage differences", len(changed), sorted(changed)[:10])
        if changed:
            failures.add("stage_difference")
    raise SystemExit(int(bool(failures)))


if __name__ == "__main__":
    main()
