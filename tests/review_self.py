import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class PositionalCompiler(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.source = self.work / "main.csec"
        self.output = self.work / "main.c"

    def emit(self, mode, expected=0):
        result = subprocess.run([self.compiler, self.source, self.output, mode],
                                capture_output=True, timeout=30)
        self.assertEqual(result.returncode, expected, result)

    def execute(self, body, expected):
        self.source.write_text("def main(): Int {\n" + body + "\n}", encoding="utf-8")
        self.emit("c")
        cc = os.environ.get("CC") or shutil.which("clang") or shutil.which("cc")
        if not cc and os.name == "nt":
            cc = Path(os.environ["ProgramFiles"]) / "LLVM/bin/clang.exe"
        exe = self.work / "main.exe"
        subprocess.run([cc, self.output, "-o", exe], check=True, timeout=30)
        self.assertEqual(subprocess.run([exe], timeout=5).returncode, expected)

    def test_else_if(self):
        for x, expected in [(1, 11), (2, 12), (3, 13), (4, 14)]:
            with self.subTest(x=x):
                self.execute(f"val x: Int = {x};" + """
                    if (x == 1) { return 11; }
                    else if (x == 2) { return 12; }
                    else if (x == 3) { return 13; }
                    else { return 14; }
                    return 15;
                """, expected)

    def test_range_bound(self):
        for op, expected in [("until", 6), ("to", 10)]:
            with self.subTest(op=op):
                self.execute("""
                    var limit: Int = 4;
                    var total: Int = 0;
                    for (i <- 1 """ + op + """ limit) {
                        total = total + i;
                        limit = 1;
                    }
                    return total;
                """, expected)

    def test_maximum(self):
        self.execute("""
            var count: Int = 0;
            for (i <- 2147483647 to 2147483647) {
                count = count + 1;
                if (count == 2) { return 2; }
            }
            return count;
        """, 1)

    def test_missing_input(self):
        for mode in ("tokens", "tokenlen", "ir", "c"):
            with self.subTest(mode=mode):
                self.emit(mode, 1)
                self.assertFalse(self.output.exists())

    def test_failed_write(self):
        self.source.write_text("def main(): Int { return 0; }", encoding="utf-8")
        self.output = self.work / "missing" / "out"
        for mode in ("tokens", "tokenlen", "ir", "c", "ast", "symbols"):
            with self.subTest(mode=mode):
                self.emit(mode, 1)

    def test_empty_input(self):
        self.source.touch()
        self.emit("tokens")
        self.assertTrue(self.output.is_file())


if __name__ == "__main__":
    PositionalCompiler.compiler = Path(sys.argv.pop(1)).resolve(strict=True)
    unittest.main()
