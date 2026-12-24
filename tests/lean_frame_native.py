import os
import random
import subprocess
import tempfile
import unittest
from pathlib import Path


class Differential(unittest.TestCase):
    def test_native(self):
        rng = random.Random(0xF1A4E)
        checker = Path(__file__).resolve().parents[1] / "proofs/frame/.lake/build/bin/framecheck"
        if os.name == "nt":
            checker = checker.with_suffix(".exe")
        samples = [("", "NO_WRITE"), ("p=3;", "MAY_WRITE"),
                   ("var z=1; z=2;", "NO_WRITE"), ("while(false){}", "UNKNOWN"),
                   ("if(p==0){p=4;}", "MAY_WRITE")]
        lines, expected = [], []
        for i in range(100):
            choices = samples + [(f"f{j}(&mut p);", expected[j])
                                 for j in range(max(0, i-5), i)]
            body, status = rng.choice(choices)
            lines.append(f"def f{i}(p: &mut Int) {{ {body} }}")
            expected.append(status)
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "diff.t"
            src.write_text("\n".join(lines))
            ir = src.with_suffix(".ir")
            run = subprocess.run([os.environ["TESS"], "--verify", "--verify-frame",
                                  "--frame-ir", ir, "--frame-checker", checker, src],
                                 capture_output=True, text=True, timeout=120)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("frame: Lean checked", run.stdout)
            self.assertEqual([line.split()[4] for line in ir.read_text().splitlines()], expected)


if __name__ == "__main__":
    unittest.main()
