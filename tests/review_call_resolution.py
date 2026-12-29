from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


overloads = [
    'def pick(x: Double): String = "wrong"',
    "def pick(x: Long): Int { if (x == -17) { return 4; } return 8; }",
    "def tag(x: Double): Int { if (x == 9.0) { return 21; } return 22; }",
    "def tag(x: Int): Int = x",
]

calls = """
var hits: Int = 0;
def tick(n: Int): Int { hits = hits + 1; return n; }
template<typename T>
def keep(x: T): T = x
def main(): Int {
    if (tag(pick(tick(-17))) != 4 || hits != 1) { return 1; }
    if (tag(keep<Int>(tick(7))) != 7 || hits != 2) { return 2; }
    if (tag(abs(tick(-9))) != 21 || hits != 3) { return 3; }
    if (tag(keep<Double>(7.5)) != 22) { return 4; }
    return 0;
}
"""


class CallResolution(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)

    def compile_source(self, name, source):
        path = self.root / f"{name}.t"
        path.write_text(source, encoding="utf-8")
        ir = path.with_suffix(".ll")
        ir.unlink(missing_ok=True)
        result = subprocess.run([self.compiler, "--emit-ir", path, "-o", ir], cwd=self.root,
                                capture_output=True, timeout=30, text=True, errors="replace")
        return result, ir

    def test_nested_calls(self):
        for name, order in (("forward", overloads), ("reverse", reversed(overloads))):
            with self.subTest(order=name):
                result, ir = self.compile_source(name, "\n".join(order) + calls)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                subprocess.run([self.compiler, "--run-ir", ir], cwd=self.root, check=True, timeout=30)

    def test_context_from_viable_overloads(self):
        choices = [
            "def number(x: ui8): Int = 1",
            "def number(x: String): Int = 2",
            "def empty(x: Array[Int]): Int = 3",
            "def empty(x: String): Int = 4",
            "def choose(x: ui8, key: Int): Int = 5",
            "def choose(x: ui16, key: String): Int = 6",
        ]
        main = """
def main(): Int {
    val key = 1;
    if (number(17) != 1 || empty([]) != 3) { return 1; }
    if (choose(17, 1) != 5 || choose(17, key) != 5) { return 2; }
    if (choose(257, "str") != 6) { return 3; }
    if (number(10 + 7) != 1 || number(0x11) != 1) { return 4; }
    if (number(if (key == 1) { 17 } else { 18 }) != 1) { return 5; }
    return 0;
}
"""
        for order in (choices, choices[::-1]):
            with self.subTest(first=order[0]):
                result, ir = self.compile_source("context", "\n".join(order) + main)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                subprocess.run([self.compiler, "--run-ir", ir], cwd=self.root, check=True, timeout=30)

    def test_invalid_contextual_argument(self):
        choices = ["def pick(x: ui8): Int = 1", "def pick(x: String): Int = 2"]
        for order in (choices, choices[::-1]):
            for argument, error in (("256", "Integer literal 256 out of range for ui8"),
                                    ("true", "no matching overload for 'pick'")):
                with self.subTest(first=order[0], argument=argument):
                    source = "\n".join(order) + f"\ndef main(): Int = pick({argument})\n"
                    result, ir = self.compile_source("invalid", source)
                    self.assertEqual(result.returncode, 1, result)
                    self.assertIn(error, result.stderr)
                    self.assertFalse(ir.exists())

    def test_ownership_follows_selected_overload(self):
        choices = ["def pick(x: Int): Int = 0", "def pick(x: box Int): Int = 1"]
        for order in (choices, choices[::-1]):
            for kind, transfer, expected in [("Int", "", 0), ("box Int", "<- ", 1), ("box Int", "", None)]:
                with self.subTest(first=order[0], kind=kind, transfer=transfer):
                    main = f"def main(): Int {{ val x: {kind} = 17; return pick({transfer}x); }}"
                    result, ir = self.compile_source("ownership", "\n".join(order + [main]))
                    if expected is None:
                        self.assertEqual(result.returncode, 1, result)
                        self.assertIn("ownership transfer to 'pick' requires '<-'", result.stderr)
                        self.assertFalse(ir.exists())
                    else:
                        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                        run = subprocess.run([self.compiler, "--run-ir", ir], capture_output=True, timeout=30)
                        self.assertEqual(run.returncode, expected, run)

    def test_local_closure_shadows_global_function(self):
        source = """def shadow(x: Int): Int = 31
def main(): Int {
    val factor = 3;
    val shadow = [=](x: Int) -> { return x * factor; };
    return shadow(4);
}
"""
        result, ir = self.compile_source("shadow", source)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        run = subprocess.run([self.compiler, "--run-ir", ir], capture_output=True, timeout=30)
        self.assertEqual(run.returncode, 12, run)

    def test_invalid_overload(self):
        for name, args in (("type", '"bad"'), ("arity", "1, 2")):
            with self.subTest(reason=name):
                source = "\n".join(overloads) + f"\ndef main(): Int = tag({args})\n"
                result, ir = self.compile_source(name, source)
                self.assertEqual(result.returncode, 1, result)
                self.assertIn(f"{name}.t:5:19: error: no matching overload for 'tag'", result.stderr)
                self.assertFalse(ir.exists())


if __name__ == "__main__":
    CallResolution.compiler = Path(sys.argv.pop(1)).resolve(strict=True)
    unittest.main()
