import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BATCH = ROOT / "tests" / "frame_batch"
SOURCE = BATCH / "batch.t"
PROOF = ROOT / "proofs" / "frame" / "Batch.lean"


class BatchExecution(unittest.TestCase):
    def invoke(self, records, replacement=None):
        with tempfile.TemporaryDirectory() as directory:
            path = SOURCE
            if replacement:
                original = SOURCE.read_text(encoding="utf-8")
                before, after = replacement
                self.assertEqual(original.count(before), 1)
                path = Path(directory) / "mutant.t"
                path.write_text(original.replace(before, after), encoding="utf-8")
            args = [part for pair in records for part in pair]
            run = subprocess.run([os.environ["TESS"], "--run", path, "--", *args],
                                 capture_output=True, text=True, timeout=20, cwd=ROOT)
            return run.returncode, run.stdout.splitlines(), run.stderr

    def test_order(self):
        a, b, c = ("A", "ok"), ("B", "err"), ("C", "ok")
        d = ("D", "err")
        for records, tried, success, errors in [
            ([a, b, c], "A B C", "A C", "B"),
            ([b, a, c], "B A C", "A C", "B"),
            ([a, c, b], "A C B", "A C", "B"),
            ([a, b, d, c], "A B D C", "A C", "B D"),
            ([b, d], "B D", "", "B D"),
            ([a, a, c], "A A C", "A A C", ""),
            ([], "", "", ""),
        ]:
            with self.subTest(records=records):
                rc, lines, err = self.invoke(records)
                self.assertEqual(rc, 0, err)
                self.assertEqual(len(lines), 3, lines)
                self.assertEqual(lines[0], ("attempts " + tried).rstrip())
                self.assertEqual(lines[1], ("success " + success).rstrip())
                self.assertEqual(lines[2], ("errors " + errors).rstrip())

    def test_broken_handler(self):
        records = [("A", "ok"), ("B", "err"), ("C", "ok")]
        call = 'errors = errors + " " + name;'
        rc, lines, err = self.invoke(records, (call, 'success = ""; ' + call))
        self.assertEqual(rc, 0, err)
        self.assertEqual(lines, ["attempts A B C", "success C", "errors B"])

    def test_early_exit(self):
        records = [("A", "ok"), ("B", "err"), ("C", "ok")]
        call = 'errors = errors + " " + name;'
        rc, lines, err = self.invoke(records, (call, call + " break;"))
        self.assertEqual(rc, 0, err)
        self.assertEqual(lines, ["attempts A B", "success A", "errors B"])

    def test_stalled_cursor(self):
        records = [("A", "ok"), ("B", "err"), ("C", "ok")]
        step = "cursor = cursor + 1;"
        rc, lines, err = self.invoke(records, (step, "if (status == 0) { " + step + " }"))
        self.assertEqual(rc, 70, err)
        self.assertEqual(lines, ["step limit"])

    def test_incomplete_record(self):
        rc, lines, err = self.invoke([("A",)], None)
        self.assertEqual(rc, 2, err)
        self.assertEqual(lines, ["invalid batch"])


class BatchProof(unittest.TestCase):
    def test_prefix_and_termination(self):
        self.assertTrue(PROOF.exists(), PROOF)
        source = PROOF.read_text(encoding="utf-8")
        self.assertNotRegex(source, r"\b(sorry|admit|axiom|unsafe|partial)\b")
        checks = (BATCH / "Checks.lean").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "CheckBatch.lean"
            file.write_text(source + "\n" + checks, encoding="utf-8")
            run = subprocess.run([os.environ.get("LEAN", "lean"), str(file)],
                                 cwd=PROOF.parent, text=True, encoding="utf-8",
                                 capture_output=True, timeout=120)
        log = run.stdout + run.stderr
        self.assertEqual(run.returncode, 0, log)
        for name in ["prefix", "decreases", "complete"]:
            line = next((s for s in log.splitlines() if "'Batch." + name + "'" in s), "")
            self.assertIn("axioms", line, log)
            if "does not depend on any axioms" not in line:
                matches = re.search(r"\[([^\]]*)\]", line)
                self.assertIsNotNone(matches, log)
                self.assertLessEqual(set(matches[1].split(", ")),
                                     {"propext", "Quot.sound", "Classical.choice"})


if __name__ == "__main__":
    unittest.main()
