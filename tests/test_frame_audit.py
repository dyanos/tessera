import unittest

from test_frame_verification import Frame as _Frame


class Audit(unittest.TestCase):
    run_case = _Frame.run_case
    fails_assert = _Frame.fails_assert

    def test_body(self):
        for body, status in [
            ("var x = 3; x = 9;", "NO_WRITE"),
            ("if (p == 0) { p = 9; }", "MAY_WRITE"),
            ("p++;", "MAY_WRITE"),
            ("if (p == 5) { return; }", "NO_WRITE"),
            ('val x = "a".trim();', "UNKNOWN"),
            ('p = 9; val x = "a".trim();', "UNKNOWN"),
        ]:
            with self.subTest(body=body):
                base = self.fails_assert(self.run_case(body))
                audit = self.fails_assert(self.run_case(body, "--audit-frame"))
                self.assertIn("frame: opaque arg=0 " + status, audit)
                lines = [s for s in audit.splitlines() if "frame:" in s]
                self.assertEqual(len(lines), 1)
                self.assertIn("frame.csec:4", lines[0])
                self.assertIn("reason=", lines[0])
                self.assertEqual(base, audit.replace(lines[0] + "\n", ""))


del _Frame

if __name__ == "__main__":
    unittest.main()
