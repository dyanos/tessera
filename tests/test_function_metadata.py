"""Tessera CLI integration tests. Run with Python 3.9+ and TESS set."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

WORDS = "requires ensures effects cost memory parallelizable".split()
CLAUSES = ["requires n >= 0", "ensures result == n", "effects { Allocate }",
           "cost O(n)", "memory O(1)", "parallelizable"]


def source(header, body="{ return n; }", arg="7"):
    return (f"def keep(n: Int): Int\n    {header}\n{body}\n"
            f"def main(): Int {{ return keep({arg}); }}\n")


class Metadata(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tess = shutil.which(os.environ.get("TESS", "tess"))
        if not cls.tess:
            raise RuntimeError("Set TESS to the compiler executable")

    def invoke(self, code, mode):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "case.t"
            src.write_text(code, encoding="utf-8")
            args = [self.tess, mode, str(src)]
            if mode == "--emit-ir":
                args.extend(["-o", str(src.with_suffix(".ll"))])
            p = subprocess.run(args, capture_output=True, timeout=60,
                               text=True, errors="replace")
            log = p.stdout + p.stderr
            if mode == "--emit-ir" and p.returncode == 0:
                self.assertGreater(src.with_suffix(".ll").stat().st_size, 0)
            return p.returncode, log

    def run_ok(self, code):
        status, log = self.invoke(code, "--emit-ir")
        self.assertEqual(status, 0, log)
        status, log = self.invoke(code, "--run")
        self.assertEqual(status, 7, log)

    def reject(self, code, word, mode="--emit-ir"):
        status, log = self.invoke(code, mode)
        self.assertGreater(status, 0, log)
        self.assertNotRegex(log.lower(), r"segmentation fault|internal compiler error|stack trace")
        self.assertIn(word, log.lower(), log)

    def test_baseline(self):
        self.run_ok(source(""))
        self.run_ok(source("[% requires n >= 0; ensures result == n %]"))

    def test_independent(self):
        for clause in CLAUSES + ["effects {}", "effects { IO, Random }"]:
            with self.subTest(clause=clause):
                self.run_ok(source(clause))

    def test_combinations(self):
        for header in ["\n    ".join(CLAUSES), " ".join(reversed(CLAUSES)),
                       "memory O(n * n) // note\n cost O(1) parallelizable",
                       "effects {} [% requires n >= 0 %] cost O(n)"]:
            with self.subTest(header=header):
                self.run_ok(source(header))
        self.run_ok(source("cost O(1) parallelizable", "= n;"))
        self.run_ok("def noop() effects {} {}\ndef main(): Int { noop(); return 7; }")

    def test_identifiers(self):
        for w in WORDS:
            with self.subTest(word=w):
                self.run_ok(f"def {w}(x: Int): Int {{ return x; }}\n"
                            f"def main(): Int {{ return {w}(7); }}")
                self.run_ok(f"def keep({w}: Int): Int requires {w} >= 0 "
                            f"{{ return {w}; }}\n"
                            f"def main(): Int {{ val {w} = 7; return keep({w}); }}")

    def test_diagnostics(self):
        for bad in ["cost O()", "memory O(n + )", "effects { IO, }",
                    "effects { IO IO }", "effects { IO, IO }", "cost O(f(n))",
                    "memory O(n = 1)", "cost O(n) cost O(1)",
                    "memory O(n) memory O(1)", "effects {} effects {}",
                    "parallelizable parallelizable", "parallelizable(false)"]:
            with self.subTest(bad=bad):
                self.reject(source(bad), bad.split("(")[0].split()[0])

    def test_contracts(self):
        header = " ".join(CLAUSES)
        status, log = self.invoke(source(header), "--verify")
        self.assertEqual(status, 0, log)
        self.reject(source(header, arg="-1"), "requirement", "--verify")
        self.reject(source(header, body="{ return 0; }"), "ensures", "--verify")


if __name__ == "__main__":
    unittest.main(verbosity=2)
