import os
import shutil
import subprocess
import unittest
from pathlib import Path


class Runner(unittest.TestCase):
    def test_original(self):
        for prefix, rc, count in [("01", 0, 0), ("05", 1, 7)]:
            path, = Path(__file__).with_name("verify").glob(prefix + "*.csec")
            proc = subprocess.run([os.environ["TESS"], "--verify", path],
                                  capture_output=True, text=True, timeout=60)
            self.assertEqual(proc.returncode, rc, proc.stderr)
            self.assertIn(f"{count} error(s)", proc.stdout)
            for line in path.with_suffix(".expected").read_text(encoding="utf-8-sig").splitlines():
                self.assertIn(line, proc.stdout)
            self.assertNotIn("frame:", proc.stdout)

    def test_selection(self):
        cmd = [shutil.which("pwsh") or "powershell", "-NoProfile", "-File",
               Path(__file__).with_name("run_verify.ps1"), "-Compiler"]
        for compiler, pattern, success in [(os.environ["TESS"], "*", True),
                                            (os.environ["TESS"], "missing", False),
                                            ("missing-tess.exe", "01*", False)]:
            with self.subTest(compiler=compiler, pattern=pattern):
                p = subprocess.run([*cmd, compiler, "-Filter", pattern],
                                   capture_output=True, text=True, errors="replace", timeout=120)
                self.assertEqual(p.returncode == 0, success, p.stdout + p.stderr)
                if success:
                    fixtures = list(Path(__file__).with_name("verify").glob("*.csec"))
                    self.assertIn(f"verify: {len(fixtures)} passed, 0 failed", p.stdout)


if __name__ == "__main__":
    unittest.main()
