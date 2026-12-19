from pathlib import Path
import subprocess
import sys
import tempfile


compiler = Path(sys.argv[1] if len(sys.argv) > 1 else "x64/Release/tess.exe").resolve()


def check(command, status, lines):
    result = subprocess.run(command, capture_output=True, timeout=20)
    assert result.returncode == status, result
    assert result.stdout.decode("utf-8").splitlines() == lines, result


def check_program(source, cases):
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "main.t"
        exe = path.with_suffix(".exe")
        path.write_text(source, encoding="utf-8")
        subprocess.run([compiler, path, "-o", exe], check=True, timeout=20)
        for args, status, lines in cases:
            check([exe, *args], status, lines)
            check([compiler, "--run", path, "--", *args], status, lines)


check_program("""
def main(args: Array[String]): Int {
    println("Welcome");
    for (arg <- args) { println(arg); }
    return 17;
}
""", [
    ([], 17, ["Welcome"]),
    (["first", "two words", "--last"], 17, ["Welcome", "first", "two words", "--last"]),
])

check_program('def main(): Int { println("Ready"); return 23; }', [
    (["ignored"], 23, ["Ready"]),
])

with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "bad.t"
    path.write_text("def main(args: Array[Int]): Int { return 0; }", encoding="utf-8")
    result = subprocess.run([compiler, "--run", path], capture_output=True, timeout=20)
    assert result.returncode == 1 and b"main(args: Array[String])" in result.stderr, result
