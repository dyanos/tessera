import unittest

from test_frame_calls import verify


class Review(unittest.TestCase):
    def test_block_effects(self):
        for stmt in [
            "keep({ y = 9; 0 }, &mut y);",
            "val x = { y = 9; 0 }; keep(0, &mut y);",
            "keep(0, &mut y); val x = { y = 9; 0 };",
            "keep(0, &mut y); val x = { change(&mut y); 0 };",
        ]:
            with self.subTest(stmt=stmt):
                src = ("def keep(k: Int, p: &mut Int) {}\n"
                       "def change(p: &mut Int) { p = 9; }\n"
                       "def main(): Int { var y = 5; " + stmt + " assert(y == 5); return y; }")
                rc, log = verify(src, "--verify-frame")
                self.assertEqual(rc, 1, log)
                self.assertIn("frame: inconclusive", log)
                self.assertNotIn("verified: main", log)

    def test_statement_block_and_pure_expression(self):
        src = ("def keep(k: Int, p: &mut Int) {}\n"
               "def main(): Int { var y = 5; { y = 6; } keep({ 0 }, &mut y); "
               "assert(y == 6); return y; }")
        rc, log = verify(src, "--verify-frame")
        self.assertEqual(rc, 0, log)
        self.assertIn("verified: main", log)

    def test_contract_dependencies(self):
        bad = "def good(x: Int): Bool ensures result == true { return false; }\n"
        users = ("def keep(p: &mut Int) ensures good(5) {}\n"
                 "def main(): Int { var y = 5; keep(&mut y); assert(y == 5); return y; }\n")
        for src in [bad + users, users + bad]:
            with self.subTest(src=src):
                rc, log = verify(src, "--verify-frame")
                self.assertEqual(rc, 1, log)
                self.assertIn("'good' may return", log)
                self.assertNotIn("verified: keep", log)
                self.assertNotIn("verified: main", log)
        src = 'import "lib.t"\n' + users
        rc, log = verify(src, "--verify-frame", module=bad)
        self.assertEqual(rc, 0, log)
        self.assertIn("assuming external contract of 'good'", log)
        self.assertIn("verified: main", log)
        for flags in [(), ("--audit-frame",)]:
            rc, log = verify(src, *flags, module=bad)
            self.assertEqual(rc, 1, log)
            self.assertNotIn("assuming external contract", log)

    def test_unrelated_lambda(self):
        for stmt in ["val f = [=]() -> { return 1; };",
                     "var z = 0; val f = [&]() -> { z = 8; return 0; };"]:
            for call in ["", "keep(&mut y);"]:
                with self.subTest(stmt=stmt, call=call):
                    src = ("def keep(p: &mut Int) {}\n"
                           "def main(): Int { var y = 5; " + stmt + call +
                           " assert(y == 5); return y; }")
                    rc, log = verify(src, "--verify-frame")
                    self.assertEqual(rc, 0, log)
                    self.assertIn("verified: main", log)
                    self.assertNotIn("inconclusive", log)
                    if call:
                        self.assertIn("frame: keep arg=0 NO_WRITE", log)

    def test_related_capture(self):
        src = ("def keep(p: &mut Int) {}\n"
               "def main(): Int { var y = 5; val f = [&]() -> { y = 9; return 0; }; "
               "f(); keep(&mut y); assert(y == 5); return y; }")
        rc, log = verify(src, "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertIn("frame: inconclusive", log)
        self.assertNotIn("verified: main", log)


if __name__ == "__main__":
    unittest.main()
