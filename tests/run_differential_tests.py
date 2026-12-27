import argparse
from contextlib import ExitStack
import os
import platform
import re
import socket
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "tests"
NETWORK = "123_network_functions.csec"
SMOKE = {
    "002_basic_functions.csec", "073_string_field_return.csec", "109_collections_and_loops.csec",
    "140_system_style_builtins.csec", "126_tensor_index_out_of_bounds.csec", "130_tensor_view.csec",
    "220_escaping_closures.csec", "241_struct_inheritance.csec", NETWORK,
    "122_global_operator_resolution.csec", "041_for_expressions_as_bounds.csec",
    "087_latex_names_and_constants.csec",
}
EXEMPT = set((TESTS / "leak_check_exempt.txt").read_text().splitlines())
LEAK = re.compile(rb"csec-leak-check: (\d+) block\(s\), (\d+) byte\(s\) not freed\r?\n")


def expectations():
    cases = {}
    files = [TESTS / "expected_results.txt"]
    if platform.system() != "Windows":
        files.append(TESTS / f"expected_results.{platform.system()}.txt")
    for path in files:
        if path.is_file():
            for line in path.read_text(encoding="utf-8").splitlines():
                if line.startswith("tests/positive/"):
                    name, compiled, status = line.split()
                    if compiled != "0":
                        raise ValueError(f"Unsupported positive expectation: {line}")
                    cases[name] = int(status)
    missing = SMOKE - {Path(name).name for name in cases}
    if missing:
        raise ValueError(f"Missing smoke cases: {missing}")
    return cases


def respond(server):
    with server.accept()[0] as client:
        client.settimeout(5)
        with client.makefile("rb") as stream:
            request = stream.readline(128)
        if request != b"GET / HTTP/1.0\r\n":
            raise ValueError(f"Unexpected request: {request!r}")
        client.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nok")


def run_case(compiler, name, level, executable, directory):
    source = ROOT / name
    env = dict(os.environ, CSEC_CACHE=str(directory), CSEC_LIB_PATH=str(ROOT / "lib"),
               PATH=str(compiler.parent) + os.pathsep + os.environ["PATH"], CSEC_LEAK_CHECK="0")
    with ExitStack() as stack:
        if source.name == NETWORK:
            server = stack.enter_context(socket.socket())
            server.bind(("127.0.0.1", 0))
            server.listen()
            server.settimeout(30)
            text = source.read_text()
            address = 'tcpConnect("127.0.0.1", 80)'
            if text.count(address) != 1:
                raise ValueError("Unexpected network test address")
            source = directory / NETWORK
            source.write_text(text.replace(address, f'tcpConnect("127.0.0.1", {server.getsockname()[1]})'))
        if executable:
            program = directory / ("sample.exe" if os.name == "nt" else "sample")
            build = subprocess.run([compiler, level, "--emit-exe", source, "-o", program],
                                   cwd=directory, env=env, input=b"", capture_output=True, timeout=120)
            if build.returncode or not program.is_file():
                raise ValueError(f"link failed: {(build.stdout + build.stderr)[-450:]!r}")
            command = [program]
        else:
            command = [compiler, level, "--leak-check", "--run", source]
            env["CSEC_LEAK_CHECK"] = "1"
        if source.name == NETWORK:
            response = stack.enter_context(ThreadPoolExecutor(1)).submit(respond, server)
        run = subprocess.run(command, cwd=directory, env=env, input=b"", capture_output=True, timeout=60)
        if source.name == NETWORK:
            response.result()
            if b"200 OK" not in run.stdout:
                raise ValueError("Missing loopback HTTP response")
        if source.name == "140_system_style_builtins.csec" and run.stdout.splitlines() != [b"value=42", b"hello world"]:
            raise ValueError(f"Unexpected console or file result: {run.stdout!r}")
    errors = (build.stderr if executable else b"") + run.stderr
    if not executable:
        leaks = LEAK.findall(errors)
        if len(leaks) != 1 or (name not in EXEMPT and leaks != [(b"0", b"0")]):
            raise ValueError(f"Leak check failed: {errors[-350:]!r}")
        errors = LEAK.sub(b"", errors)
    if name in EXEMPT:
        if b"Tensor error:" not in run.stdout + errors:
            raise ValueError("Missing tensor runtime error")
    elif any(not line.startswith(b"Warning: ") for line in errors.splitlines()):
        raise ValueError(f"Unexpected stderr: {errors[:350]!r}")
    if run.returncode < 0 or 0x80000000 <= run.returncode < 0xff000000:
        raise ValueError(f"Abnormal termination: {run.returncode}")
    return run.returncode, run.stdout, errors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("selfhost", type=Path)
    parser.add_argument("--all", action="store_true", help="run every positive expectation in both JIT modes")
    parser.add_argument("--all-aot", action="store_true", help="also link every selected example")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    compilers = [p.resolve(strict=True) for p in (args.native, args.selfhost)]
    cases = {name: code for name, code in expectations().items() if args.all or Path(name).name in SMOKE}

    def check(name):
        reference = None
        modes = [("-O0", False), ("-O2", False)]
        if args.all_aot or Path(name).name in SMOKE:
            modes.append(("-O2", True))
        for level, executable in modes:
            for compiler in compilers:
                label = f"{name} {compiler.name} {level} {'AOT' if executable else 'JIT'}"
                try:
                    with tempfile.TemporaryDirectory() as tmp:
                        result = run_case(compiler, name, level, executable, Path(tmp))
                    if result[0] % 256 != cases[name]:
                        raise ValueError(f"expected {cases[name]}, got {result[0]}: {result[1][:200]!r}")
                    if reference is None:
                        reference = result
                    elif result != reference:
                        raise ValueError(f"result differs: {str(result)[:240]} vs {str(reference)[:240]}")
                except (OSError, ValueError, subprocess.TimeoutExpired) as error:
                    print(f"{label}: {error}", flush=True)
                    return False
        return True

    with ThreadPoolExecutor(args.jobs) as pool:
        passed = sum(pool.map(check, cases))
    print(f"Differential execution: {passed}/{len(cases)} passed, "
          f"{len(cases) if args.all_aot else len(SMOKE)} AOT cases selected")
    return int(passed != len(cases))


if __name__ == "__main__":
    raise SystemExit(main())
