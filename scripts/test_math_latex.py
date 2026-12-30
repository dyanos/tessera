from pathlib import Path
import unittest

from scripts.math_latex import export, reverse


class MathLatexTests(unittest.TestCase):
    def test_attention(self):
        source = r"""math {
    S := \frac{Q K'}{\sqrt{8}} + M
    P := \softmax_1(S)
    y[:,h*8:h*8+8] = P V
    return P * W_up'
}
"""
        display = export(source)
        self.assertIn(r"S &:= \frac{Q K^{\top}}{\sqrt{8}} + M", display)
        self.assertIn(r"P &:= \operatorname{softmax}_{1}(S)", display)
        self.assertIn(r"y[:,h\cdot 8:h\cdot 8+8] &= P V", display)
        self.assertIn(r"&\mathbf{return}\; P \odot W_{up}^{\top}", display)
        self.assertEqual(reverse(display), source)

    def test_multiple_blocks(self):
        source = r"""
        // math { ignored }
        val text = "math { ignored }";
        math { a := \mean_1(x); b := \rsqrt(a) /* } */ }
        math {
            c := \max_0(
                x + b) // }
            return \sum_1(c)
        }
        """
        display = export(source)
        self.assertEqual(display.count(r"\begin{aligned}"), 2)
        self.assertNotIn("ignored", display)
        self.assertIn(r"\operatorname{mean}_{1}(x)", display)
        self.assertIn(r"\operatorname{rsqrt}(a)", display)
        self.assertIn(r"\max_{0}", display)
        self.assertIn(r"\sum_{1}(c)", display)
        self.assertEqual(export(reverse(display)), display)

    def test_malformed_input(self):
        for source in ["math { x := 42", "math { x := (a] }", "math { no }"]:
            with self.assertRaises(ValueError):
                export(source)
        with self.assertRaises(ValueError):
            reverse(r"\[x = y\]")

    def test_tiny_gpt(self):
        demo = Path(__file__).resolve().parents[1] / "examples" / "tiny_gpt"
        for name in ["attention", "blocks", "equation_layers", "output"]:
            with self.subTest(name=name):
                display = export((demo / f"{name}.csec").read_text(encoding="utf-8"))
                self.assertEqual(export(reverse(display)), display)


if __name__ == "__main__":
    unittest.main()
