import re
import unittest
from pathlib import Path
from test_frame_calls import verify


class Extended(unittest.TestCase):
    def run_program(self, code, expected, *messages):
        rc, log = verify(code, "--verify-frame", "--frame-extended")
        self.assertIn("verify:", log)
        self.assertEqual(rc, expected, log)
        for message in messages:
            self.assertIn(message, log)
        return log

    def test_loops(self):
        code = next(Path(__file__).parent.glob("verify/05*.csec")).read_text()
        log = self.run_program(code, 1, "verified: loopy")
        self.assertEqual(re.findall(r"frame.csec:(\d+): error:", log), ["15","36","46","57","59"])
        for change in ["z = 1;", "bump(&mut z);"]:
            with self.subTest(change=change):
                self.run_program(code.replace("opaque(&mut z);", "opaque(&mut z);" + change), 1,
                                 "assertion 'z == 0' may fail")

    def test_condition(self):
        self.run_program("def pred(p: &mut Int): Bool {p=9; return false;} "
                         "def main(): Int {var x=0; while(pred(&mut x)) {} assert(x==0);return 0;}",
                         1, "frame: inconclusive")

    def test_origin(self):
        for body, status, rc in [("p.b=9;", "NO_WRITE", 0),
                                 ("p.a=9;", "MAY_WRITE", 1),
                                 ("var q=new Pair(1,2); q.a=9;", "NO_WRITE", 0),
                                 ("val q=p; q.a=9;", "UNKNOWN", 1)]:
            with self.subTest(body=body):
                code = ("class Pair(var a: Int, var b: Int) {} "
                        "def touch(p: &mut Pair) {" + body + "} "
                        "def main(): Int {var x=new Pair(5,6); touch(&mut x); assert(x.a==5); return 0;}")
                self.run_program(code, rc, "field=a " + status, "verified: main" if not rc else "may fail")

    def test_status(self):
        for body, rc, diagnostic in [
            ("if(p==0){return 1;} return 0;", 0, "verified: work"),
            ("p=8; return 1;", 1, "error return may change"),
            ("p=8; return 0;", 1, "normal return may change"),
            ("assert(false); return 0;", 1, "frame: inconclusive")]:
            with self.subTest(body=body):
                self.run_program("def work(p: &mut Int): Int {" + body + "}", rc, diagnostic)


if __name__ == "__main__":
    unittest.main()
