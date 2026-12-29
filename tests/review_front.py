import subprocess
import sys
import tempfile
from pathlib import Path


compiler = Path(sys.argv[1]).resolve()
failures = []


def check(name, source, error=None):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / f"{name}.t"
        path.write_text(source, encoding="utf-8")
        mode = "--syntax-only" if error else "--run"
        result = subprocess.run([compiler, mode, path], stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, errors="replace", timeout=60)
        passed = result.returncode == 0
        if error:
            passed = not passed and error in result.stdout
        if not passed:
            failures.append(name)
            print(name, result.returncode, result.stdout)


check("chain", """
var calls: Int = 0;
def mark(v: Int): Int {
    calls = calls * 10 + v;
    return v;
}
def main(): Int {
    if (3 < 2 < mark(4) < 5 or calls != 0) { return 1; }
    if (mark(3) > mark(4) > mark(2) > 0 or calls != 34) { return 2; }
    calls = 0;
    if (!(mark(1) < mark(2) <= mark(3) < mark(4)) or calls != 1234) { return 3; }
    return 0;
}
""")

check("capture", """
def main(): Int {
    var x: Int = 0;
    val outer = (v: Int) -> {
        val inner = (x: Int) -> x + 1;
        x = inner(v);
        x;
    };
    return outer(1);
}
""", "assigning the captured variable 'x'")

check("interpolation", """
precedencegroup Link {
    higherThan: Addition;
    lowerThan: Multiplication;
    associativity: none;
}
infix operator <+> : Link;
struct D(v: Int);
def operator <+>(a: D, b: D): Int = a.v + b.v
def main(): Int {
    val d = new D(9);
    if ("value=${d <+> d} / ${d <+> d}" != "value=18 / 18") { return 1; }
    return 0;
}
""")

if failures:
    sys.exit("failed " + ", ".join(failures))
print("front-end regression checks passed")
