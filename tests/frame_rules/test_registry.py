import json
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts/frame_rules"))
from registry import Registry, Rejected, seal


class Rules(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.work.cleanup)
        cls.sealed = Path(cls.work.name) / "build"
        seal(cls.sealed)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.store = self.root / "store"
        shutil.copytree(self.sealed, self.store)
        self.source = self.root / "target.csec"
        self.dep = self.root / "dep.t"
        self.dep.write_text("def helper(): Int { return 0; }\n")
        self.source.write_text('import "dep.t";\ndef opaque(p: &mut Int) {}\n'
                               'def main(): Int { var y = 5; opaque(&mut y); assert(y == 5); return y; }\n')
        self.compiler = Path(os.environ["TESS"])
        self.db = Registry(self.store, self.compiler, self.source, [])
        self.rule = self.db.proposal()
        self.rows = ["F1 0 0 1 NO_WRITE s | s", "F1 1 0 1 MAY_WRITE w:0 | w:0",
                     "F1 2 0 1 UNKNOWN u | u"]

    def test_counterexamples(self):
        for status in ("MAY_WRITE", "UNKNOWN"):
            with self.subTest(status=status):
                candidate = self.db.proposal()
                candidate["table"][status] = "NO_WRITE"
                with self.assertRaisesRegex(Rejected, "counterexample"):
                    self.db.register(candidate, self.rows)
        with self.assertRaises(Rejected):
            self.db.lookup()

    def test_proof_and_schema(self):
        for field, value in [("seal", "0" * 64), ("proof", "obsolete"), ("schema", "F0"),
                             ("command", "echo injected"), ("counterexample", "s"),
                             ("reason", "")]:
            with self.subTest(field=field), self.assertRaises(Rejected):
                self.db.register(dict(self.rule, **{field: value}), self.rows)

    def test_no_improvement(self):
        candidate = self.db.proposal()
        candidate["table"] = {s: "UNKNOWN" for s in candidate["table"]}
        with self.assertRaisesRegex(Rejected, "improvement"):
            self.db.register(candidate, self.rows)
        self.db.register(self.rule, self.rows)
        with self.assertRaises(Rejected):
            self.db.register(self.rule, self.rows)
        candidate = self.db.proposal()
        candidate["table"]["MAY_WRITE"] = "UNKNOWN"
        with self.assertRaises(Rejected):
            self.db.register(candidate, self.rows)

    def test_forged_ir(self):
        for row in ["F1 0 0 1 NO_WRITE u | s", "F1 0 0 1 NO_WRITE w:0 | w:0",
                    "F1 0 0 1 NO_WRITE u | u", "F1 0 0 1 UNKNOWN u | u"]:
            with self.subTest(row=row), self.assertRaises(Rejected):
                self.db.register(self.rule, [row])

    def test_stale(self):
        self.db.register(self.rule, self.rows)
        for path in (self.source, self.dep, self.store / "checker.exe"):
            old = path.read_bytes()
            path.write_bytes(old + b"\n")
            with self.subTest(path=path), self.assertRaises(Rejected):
                self.db.lookup()
            path.write_bytes(old)
        for compiler, flags in [(self.dep, []), (self.compiler, ["--verify-wrap"])]:
            with self.assertRaises(Rejected):
                Registry(self.store, compiler, self.source, flags).lookup()

    def test_ambiguous(self):
        self.source.write_text("import std.io\n")
        with self.assertRaises(Rejected):
            self.db.register(self.rule, self.rows)

    def test_history(self):
        partial = self.db.proposal()
        partial["table"]["MAY_WRITE"] = "UNKNOWN"
        first = self.db.register(partial, self.rows)
        self.assertEqual(first["results"], ["NO_WRITE", "UNKNOWN", "UNKNOWN"])
        full = self.db.register(self.rule, self.rows)
        self.assertNotEqual(first["key"], full["key"])
        self.assertEqual(self.db.lookup(), full)
        self.assertEqual(full["results"], ["NO_WRITE", "MAY_WRITE", "UNKNOWN"])
        self.assertEqual(full["holdout"], {"unknown": 2, "total": 7, "false_no_write": 0})
        self.assertEqual(full["regression"], {"unknown": 3, "total": 9, "false_no_write": 0})
        self.assertEqual(self.db.rollback(), first)
        self.assertEqual(self.db.lookup(), first)
        with self.assertRaises(Rejected):
            self.db.rollback()

    def test_native(self):
        record = self.db.register(json.loads(json.dumps(self.rule)))
        self.assertIn("NO_WRITE", record["results"])
        self.assertEqual(self.db.lookup(), record)


if __name__ == "__main__":
    unittest.main()
