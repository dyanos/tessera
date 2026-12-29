import re
import subprocess
import sys
import tempfile
from pathlib import Path

compiler = Path(sys.argv[1]).resolve()
experimental = ["--experimental-dispatch"]
runtime = ["--experimental-runtime-dispatch"]
failures = []


def run(*args):
    return subprocess.run([compiler, *args], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace", timeout=60)


def check(label, source, flags, targets=(), error=None):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "case.t"
        ir = path.with_suffix(".ll")
        path.write_text(source, encoding="utf-8")
        result = run(*flags, "--emit-ir", path, "-o", ir)
        issue = ""
        if error:
            if not result.returncode or "Usage:" in result.stdout or error not in result.stdout:
                issue = f"expected {error}: {result.stdout[:300]}"
        elif result.returncode:
            issue = result.stdout[:400] or str(result.returncode)
        else:
            code = ir.read_text(encoding="utf-8")
            calls = re.findall(r"\bcall [^@\n]*@([^\s(]+)\(", code)
            for target, count in targets:
                actual = sum(name.lstrip("_") == target for name in calls)
                if actual != count:
                    issue += f" {target} expected {count}, got {actual}"
            execution = run("--run-ir", ir)
            if execution.returncode:
                issue += f" exit {execution.returncode} {execution.stdout[:200]}"
        print(label, issue or "OK")
        if issue:
            failures.append(label)


sig = "(a: &Tensor<Float, :_m, :_k>, b: &Tensor<Float, :_k, :_n>): Tensor<Float, :_m, :_n> = a @ b\n"
matrix = "[@Dispatch] def matmul" + sig
for size in [2, 4, 16, 256]:
    matrix += f"[@Specialize(matmul, 100, _m == {size} and _k == {size} and _n == {size})] def exact{size}" + sig
matrix += "[@Specialize(matmul, 20, _k >= 128 and _k % 32 == 0)] def tiled" + sig
matrix += "def main(): Int {\n"
for i, (m, k, n) in enumerate([(2, 2, 2), (4, 4, 4), (16, 16, 16), (256, 256, 256), (3, 320, 5), (2, 3, 4)]):
    matrix += f"""
    val a{i} = new Tensor<Float, {m}, {k}>(1.0);
    val b{i} = new Tensor<Float, {k}, {n}>(2.0);
    val c{i} = matmul(&a{i}, &b{i});
    if (c{i}[{m-1}, {n-1}] != {2*k}.0) {{ return {i+1}; }}
"""
matrix += "return 0; }"
check("shape", matrix, [], [(f"exact{n}", 1) for n in (2, 4, 16, 256)] + [("tiled", 1), ("matmul", 1)])
check("disabled", matrix, ["--no-dispatch"], [("matmul", 6)])
api = """[@Dispatch] def identity(n: Int): Int requires n >= 0 ensures result == n { return n; }
[@Specialize(identity, 10)] def quick(n: Int): Int requires n == 7 { return 7; }
"""
main = "def main(): Int = identity(7) - 7;"
check("default", api + main, [], [("identity", 1), ("quick", 0)])
check("scalar", api + main, experimental, [("quick", 1), ("identity", 0)])
check("public", api + main.replace("identity(7)", "identity(-1)"), experimental, error="may violate")
check("ensures", api.replace("return 7;", "return 6;") + main, experimental, error="ensures")
check("ambiguous", api + api.split("\n")[1].replace("quick", "other") + "\n" + main,
      experimental, error="ambiguous")
check("signature", api.replace("quick(n: Int)", "quick(n: Boolean)") + main, experimental, error="signature")
check("target", api.replace("10)", '10, true, "missing_cpu_feature")') + main, experimental, [("identity", 1)])
dynamic = """def through(n: Int): Int requires n >= 0 { return identity(n); }
def main(): Int = through(7) + through(9) - 16;"""
check("unknown", api + dynamic, experimental, [("identity", 1), ("quick", 0)])
check("guard", api + dynamic, runtime, [("identity", 1), ("quick", 1)])
branch = """def choose(n: Int): Int {
    if (n == 7) { return identity(n); }
    return 0;
}
def main(): Int = choose(7) - 7;"""
check("branch", api + branch, experimental, [("quick", 1)])
check("mutation", api + branch.replace("return identity(n);", "var x = n; x = 9; return identity(x);").replace("- 7;", "- 9;"),
      experimental, [("identity", 1), ("quick", 0)])
if failures:
    sys.exit("failed: " + ", ".join(failures))
