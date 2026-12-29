from pathlib import Path
import subprocess
import sys
import tempfile


cases = [
    ("integer", "(): Int ensures result == 3 { return 1 + 2; }", "verified: probe"),
    ("rounded", "(): Double ensures result > 0.3 { return 0.1 + 0.2; }", "verified: probe"),
    ("rational", "(): Double ensures result == 0.3 { return 0.1 + 0.2; }", "counterexample:"),
    ("single", "(): Float ensures result == 1.00000011920928955078125f "
               "{ return 1.000000059604644775390625000001; }", "verified: probe"),
    ("tie", "(): Float ensures result == 1.0f { return 1.000000059604644775390625f; }", "verified: probe"),
    ("subnormal", "(): Double ensures result > 0.0 { return 5e-324; }", "verified: probe"),
    ("sign", "(): Double ensures 1.0 / result < 0.0 { return -0.0; }", "verified: probe"),
    ("symbolic", "(x: Float): Float requires x == 16777216.0f ensures result == x "
                 "{ return x + 1.0f; }", "verified: probe"),
    ("nan", "(x: Double): Double ensures result == x { return x; }", "counterexample:"),
    ("unsupported", "(): Double ensures true or result > 0.0 { return sqrt(9.0); }", "unsupported floating-point"),
]


def main(compiler):
    failures = 0
    with tempfile.TemporaryDirectory() as directory:
        for name, body, marker in cases:
            path = Path(directory) / (name + ".t")
            path.write_text("def probe" + body + "\ndef main(): Int { return 0; }\n", encoding="utf8")
            run = subprocess.run([compiler, "--verify", path], stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, text=True, errors="replace", timeout=30)
            success = marker.startswith("verified:")
            if (run.returncode == (0 if success else 1) and marker in run.stdout
                    and ("verified: probe" in run.stdout) == success):
                print("PASS", name)
            else:
                failures += 1
                print("FAIL", name, run.stdout)
    return int(failures != 0)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
