import hashlib
import os
import shutil
import signal
import subprocess
import sys
from pathlib import Path
from time import perf_counter_ns


ROOT = Path(__file__).resolve().parents[1]
RUNTIME = {"win32": "System.Native.dll", "darwin": "libSystem.Native.dylib"}.get(sys.platform, "libSystem.Native.so")


def alternating_runs(jobs, repeats):
    for index in range(repeats + 1):
        order = jobs if index % 2 == 0 else reversed(jobs)
        for job in order:
            yield index, job


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def peak_working_set(process):
    import ctypes

    class Counters(ctypes.Structure):
        _fields_ = [("size", ctypes.c_uint32), ("faults", ctypes.c_uint32),
                    ("peak", ctypes.c_size_t), ("remaining", ctypes.c_size_t * 7)]

    counters = Counters()
    query = ctypes.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
    query.argtypes = [ctypes.c_void_p, ctypes.POINTER(Counters), ctypes.c_uint32]
    if not query(int(process._handle), ctypes.byref(counters), ctypes.sizeof(counters)):
        raise ctypes.WinError(ctypes.get_last_error())
    return counters.peak


def wait_unix(process):
    def timeout(*_):
        raise subprocess.TimeoutExpired(process.args, 120)

    previous = signal.signal(signal.SIGALRM, timeout)
    signal.alarm(120)
    try:
        _, status, usage = os.wait4(process.pid, 0)
        process.returncode = os.waitstatus_to_exitcode(status)
        return usage.ru_maxrss * (1 if sys.platform == "darwin" else 1024)
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, previous)


def measure(command, env, rss, *, cwd=ROOT, stdout=subprocess.DEVNULL):
    start = perf_counter_ns()
    with subprocess.Popen(command, cwd=cwd, env=env, stdout=stdout) as process:
        try:
            if os.name == "nt":
                process.wait(timeout=120)
                peak = None
            else:
                peak = wait_unix(process)
        except subprocess.TimeoutExpired:
            process.kill()
            raise
        elapsed = (perf_counter_ns() - start) / 1_000_000
        if process.returncode:
            raise subprocess.CalledProcessError(process.returncode, command)
        if rss and os.name == "nt":
            peak = peak_working_set(process)
    return elapsed, peak


def runtime_environment(compiler, folder):
    (compiler.parent / RUNTIME).resolve(strict=True)
    if os.name == "nt":
        (compiler.parent / "System.Native.lib").resolve(strict=True)
    env = os.environ.copy()
    search = {"win32": "PATH", "darwin": "DYLD_LIBRARY_PATH"}.get(sys.platform, "LD_LIBRARY_PATH")
    env[search] = os.pathsep.join([str(folder), str(compiler.parent), env.get(search, "")])
    return env


def checked_runtime(compiler, folder):
    source = compiler.parent / RUNTIME
    local = folder / RUNTIME
    if not local.exists():
        shutil.copy2(source, local)
    sha = digest(local)
    if sha != digest(source):
        raise RuntimeError(f"Unexpected runtime copied to {local}")
    return sha
