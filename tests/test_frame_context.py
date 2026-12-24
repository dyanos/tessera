import unittest

from test_frame_calls import main, verify


class Context(unittest.TestCase):
    def test_short_circuit(self):
        src = ("def change(x: &mut Int): Bool { x = 9; return true; }\n"
               "def main(): Int { var y = 5; val b = true and change(&mut y); "
               "assert(y == 5); return y; }")
        rc, log = verify(src, "--verify-frame")
        self.assertEqual(rc, 1, log)
        self.assertIn("frame: inconclusive", log)
        self.assertNotIn("verified: main", log)

    def test_argument_order(self):
        src = ("def outer(k: Int, p: &mut Int) {}" +
               main.replace("outer(&mut y)", "outer(1, &mut y)"))
        rc, log = verify(src, "--verify-frame")
        self.assertEqual(rc, 0, log)
        self.assertIn("frame: outer arg=1 NO_WRITE", log)
        self.assertIn("verified: main", log)


if __name__ == "__main__":
    unittest.main()
