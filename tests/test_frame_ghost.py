import unittest
from pathlib import Path

from test_frame_calls import verify


class Ghost(unittest.TestCase):
    def test_ghost_assignment(self):
        path, = Path(__file__).with_name("verify").glob("07*.csec")
        source = path.read_text(encoding="utf-8-sig")
        base = verify(source)
        self.assertEqual(base[0], 1)
        self.assertIn("verified: withGhost", base[1])
        self.assertIn("3 error(s)", base[1])
        self.assertEqual(verify(source, "--verify-frame"), base)

    def test_local_with_ghost(self):
        src = ("def keep(q: &mut Int) {}\n"
               "def main(): Int { var y = 5; [% var k = 1; k = k + 1; %] "
               "keep(&mut y); assert(y == 5); return y; }")
        rc, log = verify(src, "--verify-frame")
        self.assertEqual(rc, 0, log)
        self.assertIn("verified: main", log)
        self.assertIn("frame: keep arg=0 NO_WRITE", log)


if __name__ == "__main__":
    unittest.main()
