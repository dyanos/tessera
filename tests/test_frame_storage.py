import unittest

from test_frame_calls import verify


class Storage(unittest.TestCase):
    def test_unresolved_contract(self):
        source = ("def f(p: Int) {} def f(p: &mut Int) requires p < 0 {}\n"
                  "def main(): Int { var y = 5; f(&mut y); assert(y == y); return y; }")
        rc, log = verify(source, "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertIn("frame: f arg=0 UNKNOWN", log)
        self.assertIn("frame: inconclusive", log)
        self.assertNotIn("verified: main", log)

    def test_unsupported_locations(self):
        for decl, body in [
            ("def f(p: &mut Int) {}", "var a = &mut y; f(&mut a);"),
            ("def f(p: &mut Int) {}", "val xs = [1,2]; f(&mut xs[0]);"),
            ("def f(p: &mut Int) {}", "if (true) { var y = 8; f(&mut y); }"),
            ("class C { def f(p: &mut Int) { p = 8; } }", "val c = new C(); c.f(&mut y);"),
        ]:
            source = decl + "\ndef main(): Int { var y = 5; " + body + " assert(y == y); return y; }"
            for flag in ["--audit-frame", "--verify-frame"]:
                with self.subTest(body=body, flag=flag):
                    rc, log = verify(source, flag)
                    self.assertIn("frame: f arg=0 UNKNOWN", log)
                    self.assertNotIn("arg=0 NO_WRITE", log)
                    if flag == "--verify-frame":
                        self.assertEqual(rc, 1, log)
                        self.assertIn("frame: inconclusive", log)
                        self.assertNotIn("verified: main", log)
                    else:
                        self.assertEqual(rc, 0, log)
                        self.assertIn("verified: main", log)


if __name__ == "__main__":
    unittest.main()
