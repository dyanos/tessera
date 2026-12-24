import unittest

from test_frame_calls import verify


class Relevance(unittest.TestCase):
    def test_implicit_mutation(self):
        for body in ["val f = [&]() -> { y = 9; return 0; }; f();",
                     "val x = { y = 9; 0 };"]:
            with self.subTest(body=body):
                src = "def main(): Int { var y = 5; " + body + " assert(y == 5); return y; }"
                rc, log = verify(src, "--verify-frame")
                self.assertEqual(rc, 1, log)
                self.assertIn("frame: inconclusive", log)
                self.assertNotIn("verified: main", log)

    def test_distinct_locations(self):
        src = ("def left(p: &mut Int) {}\ndef right(p: &mut Int) {}\n"
               "def main(): Int { var y = 5; var z = 7; left(&mut y); right(&mut z); "
               "val f = [&]() -> { z = 9; return 0; }; f(); assert(y == 5); return y; }")
        rc, log = verify(src, "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertIn("frame: inconclusive", log)
        self.assertIn("frame: left arg=0 NO_WRITE", log)
        self.assertIn("frame: right arg=0 UNKNOWN", log)
        self.assertNotIn("assertion 'y == 5' may fail", log)
        self.assertNotIn("verified: main", log)


if __name__ == "__main__":
    unittest.main()
