import subprocess
import sys
import tempfile
from pathlib import Path


cases = {
    "branch": """
def greet(i: Int): String {
    return if (i > 0) { if (i == 1) { "hello" + i } else { "hi" + i } } else { "bye" + i };
}
def main(): Int {
    val a = greet(1);
    val b = greet(2);
    val c = greet(0);
    if (a != "hello1" || b != "hi2" || c != "bye0") { return 1; }
    return 0;
}
""",
    "inclusive": """
def main(): Int {
    var count = 0;
    for (i <- 2147483646 to 2147483647) {
        if (i < 0) { return 1; }
        count += 1;
        continue;
    }
    return count - 2;
}
""",
    "exclusive": """
def main(): Int {
    val low: Int = -2147483647 - 1;
    for (i <- low until low) { return 1; }
    return 0;
}
""",
    "bounds": """
def count(flag: Bool): Int {
    var total = 0;
    for (i <- (if (flag) { 1 } else { 2 }) until (if (flag) { 4 } else { 3 })) {
        total += i;
    }
    return total;
}
def main(): Int {
    if (count(true) != 6 || count(false) != 2) { return 1; }
    return 0;
}
""",
}

proof = """
def main(): Int ensures result == 1 {
    val low: Int = -2147483647 - 1;
    for (i <- low until low) { assert(false); }
    var count = 0;
    for (i <- 2147483647 to 2147483647) { count = 1; }
    return count;
}
"""


def main():
    compiler = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        for name, source in cases.items():
            path = Path(tmp) / (name + ".t")
            path.write_text(source, encoding="utf-8")
            subprocess.run([compiler, "--run", path], check=True, timeout=30, cwd=tmp)
        if "--skip-verify" in sys.argv[2:]:
            return
        path = Path(tmp) / "proof.t"
        path.write_text(proof, encoding="utf-8")
        for flag in ("--verify", "--verify-wrap"):
            subprocess.run([compiler, flag, path], check=True, timeout=30, cwd=tmp)


if __name__ == "__main__":
    main()
