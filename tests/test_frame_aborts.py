import unittest
from test_frame_calls import verify


class Aborts(unittest.TestCase):
    def test_unknown_exit(self):
        for body in ["while(true) {}", "while(false) {}"]:
            with self.subTest(body=body):
                rc, log = verify("def work(p: &mut Int): Int {" + body + "}",
                                 "--verify-frame", "--frame-extended")
                self.assertIn("verify:", log)
                self.assertEqual(rc, 1, log)
                self.assertIn("frame: inconclusive", log)
                self.assertNotIn("verified: work", log)


if __name__ == "__main__":
    unittest.main()
