import os
import subprocess
import tempfile
import unittest
from pathlib import Path


class Frame(unittest.TestCase):
    def run_case(self, body, *flags, annotation=""):
        code = (
            f"def opaque(p: &mut Int) {annotation} {{ {body} }}\n"
            "def main(): Int {\n"
            "    var y = 5;\n"
            "    opaque(&mut y);\n"
            "    assert(y == 5);\n"
            "    return y;\n}\n"
        )
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "frame.csec"
            path.write_text(code, encoding="utf-8")
            proc = subprocess.run(
                [os.environ["TESS"], "--verify", *flags, str(path)],
                capture_output=True, text=True, errors="replace", timeout=60
            )
            log = proc.stdout + proc.stderr
            self.assertIn("verify:", log)
            return proc.returncode, log

    def fails_assert(self, result):
        rc, log = result
        self.assertEqual(rc, 1, log)
        self.assertIn("assertion 'y == 5' may fail", log)
        return log

    def test_baseline(self):
        log = self.fails_assert(self.run_case(""))
        self.assertNotIn("frame:", log)

    def test_audit(self):
        for body, status in [("", "NO_WRITE"), ("p = 9;", "MAY_WRITE"),
                             ("p = 9; p = 5;", "MAY_WRITE")]:
            with self.subTest(body=body):
                log = self.fails_assert(self.run_case(body, "--audit-frame"))
                self.assertIn("frame: opaque arg=0 " + status, log)

    def test_frame_preserve(self):
        for clause in ["", "requires p >= 0"]:
            with self.subTest(clause=clause):
                rc, log = self.run_case("", "--verify-frame", annotation=clause)
                self.assertEqual(rc, 0, log)
                self.assertIn("frame: opaque arg=0 NO_WRITE", log)
                self.assertIn("verified: main", log)
                self.assertNotIn("inconclusive", log)

    def test_frame_write(self):
        for clause in ["", "effects {}", "ensures p == 9"]:
            with self.subTest(clause=clause):
                log = self.fails_assert(self.run_case(
                    "p = 9;", "--verify-frame", annotation=clause))
                self.assertIn("frame: opaque arg=0 MAY_WRITE", log)


if __name__ == "__main__":
    unittest.main()
