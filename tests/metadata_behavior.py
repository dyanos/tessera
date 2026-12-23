import subprocess
import tempfile
import unittest
from pathlib import Path

import test_function_metadata as cli


class Behavior(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cli.Metadata.setUpClass()
        cls.compiler = cli.Metadata()

    def test_A6_ir_and_abi(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "case.t"
            ir = src.with_suffix(".ll")

            def emit(header):
                src.write_text(cli.source(header), encoding="utf-8")
                if ir.exists():
                    ir.unlink()
                p = subprocess.run([self.compiler.tess, "--emit-ir", str(src), "-o", str(ir)],
                                   timeout=60, capture_output=True)
                self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
                result = ir.read_text(encoding="utf-8")
                self.assertIn("define ", result)
                return result

            plain = emit("")
            self.assertEqual(plain, emit("effects {} cost O(1) memory O(n) parallelizable"))
            self.assertEqual(plain, emit(""))

    def test_A8_contracts(self):
        for extra in ["", "effects { IO } cost O(n) memory O(1) parallelizable"]:
            header = (f"requires nonneg: n >= 0 {extra} requires n < 10 "
                      "[% ensures same: result == n; decreases n %]")
            with self.subTest(extra=extra):
                status, log = self.compiler.invoke(cli.source(header), "--verify")
                self.assertEqual(status, 0, log)
                self.assertIn("verified: keep", log)
                self.assertIn("verified: main", log)
                self.compiler.reject(cli.source(header, arg="-1"), "nonneg: n >= 0", "--verify")
                self.compiler.reject(cli.source(header, arg="10"), "n < 10", "--verify")
                self.compiler.reject(cli.source(header, body="{ return 0; }"),
                                     "ensures same: result == n", "--verify")

    def test_method(self):
        for extra in ["", "effects { IO, io } memory O(1) parallelizable cost O((n + k) * m)"]:
            with self.subTest(extra=extra):
                self.compiler.run_ok(f"class C {{ def keep(n: Int): Int {extra} {{ return n; }} }} "
                                     "def main(): Int { val c = new C(); return c.keep(7); }")

    def test_contract_block(self):
        for extra in cli.CLAUSES[2:]:
            with self.subTest(extra=extra):
                self.compiler.reject(cli.source(f"[% {extra} %]"), extra.split()[0])


if __name__ == "__main__":
    unittest.main(verbosity=2)
