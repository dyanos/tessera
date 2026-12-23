import os
import subprocess
import tempfile
import unittest
from pathlib import Path


class SelfhostMetadata(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = Path(__file__).resolve().parents[1]
        cls.compiler = Path(os.environ["TESS"]).resolve(strict=True)
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        cls.bootstrap = cls.work / "bootstrap.exe"
        cls.env = dict(os.environ, PATH=str(cls.compiler.parent) + os.pathsep + os.environ["PATH"])
        subprocess.run([cls.compiler, "--emit-exe", "selfhost/src/compiler.csec", "-o", cls.bootstrap],
                       cwd=cls.root, env=cls.env, check=True, timeout=180)

    def compare(self, header, valid=True):
        src = self.work / "case.t"
        src.write_text(f"def keep(cost: Int): Int {header} {{ return cost; }}\n"
                       "def main(): Int { return keep(7); }", encoding="utf-8")
        for compiler in (self.compiler, self.bootstrap):
            ir = compiler == self.compiler
            out = self.work / ("native.ll" if ir else "selfhost.ll")
            out.unlink(missing_ok=True)
            args = [compiler, "--emit-ir", src, "-o", out] if ir else [compiler, src, out, "llvm"]
            p = subprocess.run(args, cwd=self.root, env=self.env, capture_output=True, timeout=60)
            if valid:
                self.assertEqual(p.returncode, 0, p)
                self.assertEqual(subprocess.run([self.compiler, "--run-ir", out], cwd=self.root,
                                                env=self.env, timeout=60).returncode, 7)
            else:
                self.assertIn(p.returncode, range(1, 128), p)

    def test_baseline(self):
        self.compare("")

    def test_metadata(self):
        for header in ["effects {}", "requires cost > 0 cost O(cost) ensures result == cost "
                       "memory O((n + m) * 2) parallelizable effects { IO, Random }",
                       "effects {} [% requires cost > 0 %] cost O(1)"]:
            with self.subTest(header=header):
                self.compare(header)

    def test_reject(self):
        for header in ["effects { IO, IO }", "cost O()", "memory O(n + )",
                       "parallelizable parallelizable"]:
            with self.subTest(header=header):
                self.compare(header, False)


if __name__ == "__main__":
    unittest.main(verbosity=2)
