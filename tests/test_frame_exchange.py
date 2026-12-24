import os
import subprocess
import tempfile
import unittest
from pathlib import Path


checker = Path(__file__).resolve().parents[1] / "proofs/frame/.lake/build/bin/framecheck"
if os.name == "nt":
    checker = checker.with_suffix(".exe")


class Exchange(unittest.TestCase):
    def invoke(self, code, *flags):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "frame.t"
            path.write_text(code)
            ir = path.with_suffix(".ir")
            p = subprocess.run([os.environ["TESS"], "--verify", *flags, "--frame-ir", ir, path],
                               capture_output=True, text=True, timeout=60)
            return p.returncode, p.stdout + p.stderr, ir.read_text() if ir.exists() else ""

    def test_export(self):
        for body, status, token in [("", "NO_WRITE", "s"), ("p=9;", "MAY_WRITE", "w:0"),
                                    ("var x=1; x=2;", "NO_WRITE", "w:1"),
                                    ("if(p==0){p=4;}", "MAY_WRITE", "b"),
                                    ("while(false){}", "UNKNOWN", "u")]:
            with self.subTest(body=body):
                rc, log, ir = self.invoke("def work(p: &mut Int) {" + body + "}", "--audit-frame")
                self.assertEqual(rc, 0, log)
                self.assertTrue(ir.startswith("F1 "), ir)
                self.assertIn(status, ir)
                source, candidate = ir.split("|")
                for text in [source, candidate]:
                    self.assertIn(token, text.split())

    def test_checker(self):
        code = ("def leaf(k: Int, p: &mut Int) {} def work(p: &mut Int) {leaf(0,&mut p);} "
                "def main(): Int {var x=5;work(&mut x);assert(x==5);return 0;}")
        rc, log, ir = self.invoke(code, "--verify-frame", "--frame-checker", checker)
        self.assertEqual(rc, 0, log)
        self.assertIn("verified: main", log)
        self.assertIn("frame: Lean checked", log)
        self.assertRegex(ir, r"c:\d+:1:0")
        rc, log, _ = self.invoke(code, "--verify-frame", "--frame-checker", "missing-frame-checker")
        self.assertNotEqual(rc, 0)
        self.assertIn("frame: inconclusive", log)
        self.assertNotIn("verified: main", log)


if __name__ == "__main__":
    unittest.main()
