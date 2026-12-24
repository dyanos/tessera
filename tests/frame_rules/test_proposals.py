import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_registry import Rules as Base


class Proposals(unittest.TestCase):
    setUpClass = classmethod(Base.setUpClass.__func__)
    setUp = Base.setUp

    def test_explain(self):
        rows = ["F1 4 1 3 UNKNOWN w:1 u b | w:1 u b",
                "F1 1 0 3 MAY_WRITE s w:0 ; | s w:0 ;",
                "F1 0 0 1 NO_WRITE s | s"]
        output = self.db.suggest(rows)
        self.assertEqual(output["unknown"], ["F1 4 1 1 UNKNOWN u | u"])
        self.assertEqual(output["rule"]["counterexample"], "w:0")
        self.assertEqual(output["rule"]["proof"], "Replay.sound")
        self.assertEqual(output["rule"]["table"]["MAY_WRITE"], "UNKNOWN")
        self.db.register(output["rule"], rows)
        upgrade = self.db.suggest(rows)["rule"]
        self.assertEqual(upgrade["table"]["MAY_WRITE"], "MAY_WRITE")
        self.db.register(upgrade, rows)
        self.assertIsNone(self.db.suggest(rows)["rule"])

    def test_invalid_unknown(self):
        from registry import Rejected
        with self.assertRaises(Rejected):
            self.db.suggest(["F1 0 0 1 UNKNOWN w:0 | w:0"])

    def test_unsupported_only(self):
        output = self.db.suggest(["F1 2 0 2 UNKNOWN u c:1:0:0 | u c:1:0:0"])
        self.assertEqual(output["unknown"], ["F1 2 0 1 UNKNOWN u | u"])
        self.assertIsNone(output["rule"])

    def test_native_provenance(self):
        from registry import Rejected
        self.db.register(self.rule, self.rows)
        with self.assertRaises(Rejected):
            self.db.lookup(native=True)


if __name__ == "__main__":
    unittest.main()
