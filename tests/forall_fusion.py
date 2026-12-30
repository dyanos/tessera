import re
import subprocess
import sys
import tempfile
from pathlib import Path

compiler = Path(sys.argv[1]).resolve()
failures = []


def run(*args):
    return subprocess.run([compiler, *args], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace", timeout=60)


def check(label, expected, body, helper=""):
    source = helper + """
def main(): Int {
    val x = new Tensor<Double, 8>(0.0);
    val y = new Tensor<Double, 8>(0.0);
""" + body + """
    return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "case.csec"
        ir = path.with_suffix(".ll")
        path.write_text(source, encoding="utf-8")
        result = run("--emit-ir", path, "-o", ir)
        issues = []
        if result.returncode:
            issues.append(f"compile exit {result.returncode} {result.stdout[:400]}")
        else:
            code = ir.read_text(encoding="utf-8")
            actual = len(re.findall(r"^forcond\d*:", code, re.MULTILINE))
            if actual != expected:
                issues.append(f"expected {expected} loops, got {actual}")
            result = run("--run-ir", ir)
            if result.returncode:
                issues.append(f"execution exit {result.returncode} {result.stdout[:400]}")
        print(label, ", ".join(issues) or "OK")
        if issues:
            failures.append(label)


check("pointwise chain", 1, r"""
    $\forall_{i<8}{x[i] = x[i] + 2.0}$;
    $\forall_{i<8}{y[i] = x[i] * 3.0}$;
    $\forall_{i<8}{x[i] = y[i] + 1.0}$;
    if (x[0] != 7.0 or x[7] != 7.0 or y[4] != 6.0) { return 1; }
""")

check("matrix chain", 2, r"""
    val a = new Tensor<Double, 2, 4>(0.0);
    val b = new Tensor<Double, 2, 4>(0.0);
    val rows = 2;
    $\forall_{i<rows,j<4}{a[i,j] = 2.0; b[i,j] = a[i,j] * 3.0}$;
    $\forall_{i<rows,j<4}{a[i,j] = b[i,j] + 1.0}$;
    if (a[1,3] != 7.0 or b[0,0] != 6.0) { return 1; }
""")

check("transpose", 4, r"""
    val a = new Tensor<Double, 2, 2>(0.0);
    val b = new Tensor<Double, 2, 2>(0.0);
    $\forall_{i<2,j<2}{a[i,j] = 1.0}$;
    $\forall_{i<2,j<2}{b[i,j] = a[j,i]}$;
    if (b[0,1] != 1.0) { return 1; }
""")

check("guarded local reduction", 3, r"""
    $\forall_{i<8}{x[i] = 1.0}$;
    $\forall_{i<8}{
        val total = \sum_{j=0}^{i} x[j];
        if (total > 1.0) y[i] = total + x[i-1]
    }$;
    if (y[0] != 0.0 or y[1] != 3.0 or y[7] != 9.0) { return 1; }
""")

check("shifted read", 2, r"""
    $\forall_{i<7}{x[i] = 2.0}$;
    $\forall_{i<7}{y[i] = x[i+1]}$;
    if (y[0] != 2.0 or y[6] != 0.0) { return 1; }
""")

check("different bounds", 2, r"""
    $\forall_{i<8}{x[i] = 2.0}$;
    $\forall_{i<7}{y[i] = x[i]}$;
    if (x[7] != 2.0 or y[6] != 2.0 or y[7] != 0.0) { return 1; }
""")

check("ordinary loops", 2, """
    for (i <- 0 until 8) { x[i] = 2.0; }
    for (i <- 0 until 8) { y[i] = x[i]; }
    if (y[7] != 2.0) { return 1; }
""")

check("call with hidden read", 2, r"""
    $\forall_{i<8}{x[i] = 2.0}$;
    $\forall_{i<8}{y[i] = \operatorname{lastValue}(&x)}$;
    if (y[0] != 2.0) { return 1; }
""", "def lastValue(x: &Tensor<Double, 8>): Double = x[7];")

sys.exit(1 if failures else 0)
