import os
import subprocess
import tempfile
import unittest
from pathlib import Path


def verify(source, *flags, module=""):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "frame.csec"
        path.write_text(source, encoding="utf-8")
        path.with_name("lib.t").write_text(module, encoding="utf-8")
        p = subprocess.run([os.environ["TESS"], "--verify", *flags, path],
                           capture_output=True, text=True, errors="replace", timeout=60)
        return p.returncode, p.stdout + p.stderr


main = "\ndef main(): Int { var y = 5; outer(&mut y); assert(y == 5); return y; }"


class Calls(unittest.TestCase):
    def check_call(self, code, *expected, module=""):
        rc, log = verify(code + main, "--audit-frame", module=module)
        self.assertEqual(rc, 1, log)
        self.assertIn("assertion 'y == 5' may fail", log)
        for name, index, status in expected:
            self.assertIn(f"frame: {name} arg={index} {status}", log)

    def test_chain(self):
        for body, status in [("", "NO_WRITE"), ("v = 9;", "MAY_WRITE")]:
            funcs = [f"def leaf(k: Int, v: &mut Int) {{ {body} }}",
                     "def inner(q: &mut Int) { leaf(0, &mut q); }",
                     "def mid(x: &mut Int) { inner(&mut x); }",
                     "def outer(p: &mut Int) { mid(&mut p); }"]
            for order in [funcs, funcs[::-1]]:
                with self.subTest(body=body, first=order[0]):
                    self.check_call("\n".join(order), ("leaf", 1, status),
                                    *((name, 0, status) for name in ["inner", "mid", "outer"]))

    def test_boundaries(self):
        for prefix, body, status in [
            ("def outer(p: Int) {}", "", "UNKNOWN"),
            ("", "outer(&mut p);", "UNKNOWN"),
            ("def other(q: &mut Int) { outer(&mut q); }", "other(&mut p);", "UNKNOWN"),
            ("external def foreign(q: &mut Int): Int;", "foreign(&mut p);", "UNKNOWN"),
            ("", "val f = [&]() -> { return p + 1; }; f();", "UNKNOWN"),
            ("", "var p = 3; p = 9;", "UNKNOWN"),
            ("macro setIt { ($x:ident) => { $x = 9; }; }", "setIt!(p);", "MAY_WRITE"),
            ("def sink(x: Int) {} def change(q: &mut Int): Int { q = 8; return 0; }",
             "sink(change(&mut p));", "MAY_WRITE"),
        ]:
            with self.subTest(body=body):
                self.check_call(prefix + "\ndef outer(p: &mut Int) { " + body + " }",
                                ("outer", 0, status))

    def test_import(self):
        for module in ["def foreign(q: &mut Int) {}", "external def foreign(q: &mut Int): Int;"]:
            with self.subTest(module=module):
                self.check_call('import "lib.t"\ndef outer(p: &mut Int) { foreign(&mut p); }',
                                ("outer", 0, "UNKNOWN"), ("foreign", 0, "UNKNOWN"), module=module)


if __name__ == "__main__":
    unittest.main()
