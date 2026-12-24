import re
import unittest
from pathlib import Path

from test_frame_calls import main, verify


class Preserve(unittest.TestCase):
    def test_modes(self):
        for flags in [(), ("--verify-wrap",), ("--verify-wrap", "--verify-overflow")]:
            with self.subTest(flags=flags):
                rc, log = verify("def inner(q: &mut Int) {}\n"
                                 "def outer(p: &mut Int) { inner(&mut p); }" + main,
                                 "--verify-frame", *flags)
                self.assertEqual(rc, 0, log)
                self.assertIn("verified: main", log)
                self.assertIn("frame: outer arg=0 NO_WRITE", log)

    def test_conservative(self):
        for decl, status in [
            ("def outer(p: Int) {} def outer(p: &mut Int) {}", "UNKNOWN"),
            ("def outer(p: &mut Int) { outer(&mut p); }", "UNKNOWN"),
            ('def outer(p: &mut Int) { val x = "a".trim(); }', "UNKNOWN"),
            ("def outer(p: &mut Int) { p = 9; p = 5; }", "MAY_WRITE"),
            ("def inner(q: &mut Int) { q = 8; } def outer(p: &mut Int) { inner(&mut p); }", "MAY_WRITE"),
            ("def outer(p: &mut Int) ensures p > 0 { p = 9; }", "MAY_WRITE"),
        ]:
            with self.subTest(decl=decl):
                rc, log = verify(decl + main, "--verify-frame")
                self.assertEqual(rc, 1, log)
                self.assertIn("assertion 'y == 5' may fail", log)
                self.assertIn("frame: outer arg=0 " + status, log)
                self.assertNotIn("verified: main", log)

    def test_contract(self):
        for clause in ["requires p < 0", "ensures p == 9", "ensures p >= 0"]:
            with self.subTest(clause=clause):
                rc, log = verify(f"def outer(p: &mut Int) {clause} {{}}" + main, "--verify-frame")
                self.assertEqual(rc, 1, log)
                self.assertIn("frame: outer arg=0 NO_WRITE", log)
                self.assertNotIn("verified: main", log)
        rc, log = verify("def outer(p: &mut Int) requires p == 5 ensures p == 5 {}" + main,
                         "--verify-frame")
        self.assertEqual(rc, 0, log)
        self.assertIn("verified: main", log)

    def test_alias(self):
        rc, log = verify("def outer(p: &mut Int) {}" +
                         main.replace("outer(&mut y);", "var a = &mut y; outer(&mut a);"),
                         "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertIn("frame: inconclusive", log)
        self.assertNotIn("verified: main", log)

    def test_hidden_effects(self):
        for stmt in ["val x = y++;", "val f = [&]() -> { y = 8; return 0; }; f();"]:
            with self.subTest(stmt=stmt):
                rc, log = verify("def outer(p: &mut Int) {}" +
                                 main.replace("assert", stmt + " assert"), "--verify-frame")
                self.assertEqual(rc, 1, log)
                self.assertIn("frame: inconclusive", log)
                self.assertNotIn("verified: main", log)

    def test_invalid_writer_contract(self):
        rc, log = verify("def outer(p: &mut Int) ensures p == 5 { p = 9; }" + main,
                         "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertIn("frame: outer arg=0 MAY_WRITE", log)
        self.assertNotIn("verified: main", log)

    def test_argument_effect(self):
        src = ("def change(a: &mut Int): Int { a = 9; return 0; } "
               "def consume(x: Int) {} "
               "def outer(p: &mut Int) { consume(change(&mut p)); }")
        rc, log = verify(src + main, "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertIn("frame: outer arg=0 MAY_WRITE", log)
        self.assertIn("assertion 'y == 5' may fail", log)

    def test_external(self):
        rc, log = verify('import "lib.t"' + main, "--verify-frame",
                         module="def outer(p: &mut Int) ensures p == 5 { p = 9; }")
        self.assertEqual(rc, 0, log)
        self.assertIn("frame: outer arg=0 UNKNOWN", log)
        self.assertIn("external contract", log)

    def test_05(self):
        source, = Path(__file__).with_name("verify").glob("05*.csec")
        rc, log = verify(source.read_text(encoding="utf-8-sig"), "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertEqual(re.findall(r"frame\.csec:(\d+): error:", log),
                         ["15", "31", "36", "46", "57", "59"], log)
        self.assertIn("6 error(s)", log)

    def test_conflict(self):
        rc, log = verify("def outer(p: &mut Int) {}" + main, "--audit-frame", "--verify-frame")
        self.assertNotEqual(rc, 0)
        self.assertIn("mutually exclusive", log)


if __name__ == "__main__":
    unittest.main()
