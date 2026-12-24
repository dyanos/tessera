import os
import random
import re
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1] / "proofs" / "frame"
EXE = ROOT / ".lake" / "build" / "bin" / ("framecheck.exe" if os.name == "nt" else "framecheck")
VERDICTS = ["NO_WRITE", "MAY_WRITE", "UNKNOWN"]


def record(code, verdict, index=0, candidate=None, decl=0):
    return f"F1 {decl} {index} {len(code.split())} {verdict} {code} | {candidate or code}"


def run(*args, data=None):
    return subprocess.run(args, cwd=ROOT, input=data, capture_output=True, text=True,
                          encoding="utf-8", errors="replace", timeout=180)


def generate(rng, depth, location, decl):
    kind = rng.choice(["skip", "write", "unsupported"] + (["branch", "seq", "call"] if depth else []))
    if kind == "skip":
        return "s", 0
    if kind == "write":
        target = rng.randrange(3)
        return f"w:{target}", int(target == location)
    if kind == "unsupported":
        return "u", 2
    if kind == "call":
        formal = rng.randrange(3)
        actual = rng.randrange(3)
        body, effect = generate(rng, depth - 1, formal, decl + 1)
        if actual != location and effect != 2:
            effect = 0
        return f"{body} c:{decl}:{formal}:{actual}", effect
    left, a = generate(rng, depth - 1, location, decl)
    right, b = generate(rng, depth - 1, location, decl)
    return f"{left} {right} {'b' if kind == 'branch' else ';'}", max(a, b)


class LeanFrame(unittest.TestCase):
    def test_proof(self):
        result = run("lake", "env", "lean", "Tests.lean")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Frame.sound", result.stdout)
        self.assertRegex(result.stdout, r"does not depend on any axioms|depends on axioms:")
        for axioms in re.findall(r"depends on axioms:\s*\[([^\]]*)\]", result.stdout):
            self.assertLessEqual(set(axioms.replace(",", " ").split()),
                                 {"propext", "Classical.choice", "Quot.sound"})
        for name in ["Frame.lean", "Main.lean", "Tests.lean"]:
            text = (ROOT / name).read_text(encoding="utf-8")
            self.assertNotRegex(text, r"\b(sorry|admit|axiom|unsafe|extern)\b")

    def test_source_and_candidate(self):
        rows = [record("s", "NO_WRITE"), record("w:0", "MAY_WRITE", decl=1),
                record("w:0 u ;", "UNKNOWN", decl=2),
                record("w:2 c:5:2:1", "MAY_WRITE", 1, decl=3)]
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "test.frame"
            path.write_text("\n".join(rows), encoding="utf-8")
            proc = run(EXE, path)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(proc.stdout.splitlines(), ["OK 0 0 NO_WRITE", "OK 1 0 MAY_WRITE",
                                                  "OK 2 0 UNKNOWN", "OK 3 1 MAY_WRITE"])

    def test_rejections(self):
        for row in ["", "F2 0 0 1 NO_WRITE s | s", "F1 0 0 2 NO_WRITE s | s",
                    "F1 0 0 1 NO_WRITE s |", "F1 0 0 1 NO_WRITE s",
                    record("w:0", "NO_WRITE"), record("u", "NO_WRITE"), record("s", "UNKNOWN"),
                    record("x", "NO_WRITE"), record("s s", "NO_WRITE"), record("s ;", "NO_WRITE"),
                    record("s c:0:1:0", "NO_WRITE"), record("w:0 s ;", "NO_WRITE", candidate="s"),
                    record("w:1 c:2:1:0", "NO_WRITE", candidate="w:1 c:2:0:0"),
                    record("s c:2:1:0", "NO_WRITE", candidate="s c:2:1:1"),
                    record("s c:2:1:0", "NO_WRITE", candidate="s c:3:1:0"),
                    record("s", "NO_WRITE") + "\n" + record("u", "NO_WRITE", decl=2)]:
            with self.subTest(row=row):
                result = run(EXE, data=row)
                self.assertEqual(result.returncode, 1, result)
                self.assertEqual(result.stdout, "")

    def test_random_ir(self):
        rng = random.Random(0xF1A4E)
        rows, expected = [], []
        for i in range(1000):
            location = rng.randrange(3)
            code, effect = generate(rng, 5, location, 1001)
            rows.append(record(code, VERDICTS[effect], location, decl=i))
            expected.append(f"OK {i} {location} {VERDICTS[effect]}")
        result = run(EXE, data="\n".join(rows))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), expected)


if __name__ == "__main__":
    unittest.main()
