# Exporting math blocks

Run these commands from the repository root with Python 3.9 or later.

```sh
python scripts/math_latex.py examples/tiny_gpt/attention.csec -o attention.tex
python scripts/math_latex.py --reverse attention.tex -o attention.math.csec
```

The exporter extracts each nonempty `math { ... }` block in source order.
Include the resulting displays in a LaTeX document with `\usepackage{amsmath}`
and `\input{attention.tex}`. Omit the input path to read stdin or `-o` to
write stdout. Use separate output paths to preserve the original program.

```ts
math {
    S := Q K' / \sqrt{8} + M
    P := \softmax_1(S)
    return P V
}
```

```latex
\[
\begin{aligned}
    S &:= Q K^{\top} / \sqrt{8} + M \\
    P &:= \operatorname{softmax}_{1}(S) \\
    &\mathbf{return}\; P V
\end{aligned}
\]
```

The tool translates transpose, `*`, numeric axis suffixes on `\mean`, `\sum`,
`\max`, `\softmax`, and `\rsqrt` calls. It renders `*` as `\odot` in formulas
and `\cdot` in slice indices. Other LaTeX commands pass through unchanged.

`--reverse` reads the generated `aligned` displays with their original row
boundaries. It returns only the math blocks, normalizing whitespace and
operator spellings. Comments, function definitions and surrounding Tessera
code are omitted. Arbitrary TeX documents and custom macros are outside the
supported format.
