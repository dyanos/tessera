from pathlib import Path
import re
import subprocess
import sys
import tempfile


compiler = Path(sys.argv[1] if len(sys.argv) > 1 else "x64/Release/tess.exe").resolve()


def check(source, diagnostic="", lines=(), encoding="utf-8"):
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "input.t"
        path.with_name("lib.t").write_text("def answer(): Int = 0", encoding="utf-8")
        path.write_text(source, encoding=encoding)
        result = subprocess.run(
            [compiler, "--syntax-only" if diagnostic else "--run", path],
            capture_output=True, timeout=20,
        )
        output = result.stderr.decode("utf-8", errors="replace")
        assert result.returncode == int(bool(diagnostic)), output
        if diagnostic:
            found = re.findall(re.escape(diagnostic) + r".*?at line (\d+)", output)
            assert tuple(map(int, found)) == lines, output


for encoding in ("utf-8", "utf-8-sig"):
    check("class Empty { // 한글 설명\n}\ndef main(/* 매개변수 없음 */): Int { return 0; }", encoding=encoding)

check('import "lib.t"; // 한글\ndef main(): Int = answer()')
check('import "lib.t" = lib; /* 한글 */\ndef main(): Int = lib.answer()')
check("def f(): Int {\n var a = ;\n var b = ;\n return 0;\n}\ndef main(): Int { var c = ; return 0; }",
      "Parser Error:", (2, 3, 6))
check("`\n`", "Lexing failed:", (1, 2))
