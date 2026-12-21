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

with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "input.t"
    lib = path.with_name("lib.t")
    lib.write_text("def f(): Int {\n\t/* 한글 */ var x = ;\n return 0;\n}", encoding="utf-8-sig")
    path.write_text('import "lib.t";\ndef main(): Int {\n var y = ;\n return 0;\n}', encoding="utf-8")
    result = subprocess.run([compiler, "--syntax-only", path], capture_output=True, timeout=20)
    output = result.stderr.decode("utf-8").replace("\r\n", "\n")
    assert result.returncode == 1, output
    assert f"{lib}:2:23\n\t/* 한글 */ var x = ;\n\t{' ' * 19}^" in output, output
    assert f"{path}:3:10\n var y = ;\n         ^" in output, output
    assert "2 syntax error(s)" in output, output


with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "input.t"
    lib = path.with_name("lib.t")
    lib.write_text("""def choose(n: Int): Int {
    n match {
        case 1 => 1
        case _ => {
            println("retry");
        }
    }
    return 0;
}
def invalid(n: Int): Int {
    n match {
        case 1 => return "wrong";
        case _ => println("retry");
    }
    return 0;
}
""", encoding="utf-8")
    path.write_text('import "lib.t";\ndef main(): Int {\n    val x: Int = "oops";\n    return missing;\n}', encoding="utf-8")
    result = subprocess.run([compiler, "--emit-ir", path], cwd=folder, capture_output=True, timeout=20)
    output = result.stderr.decode("utf-8", errors="replace").replace("\r\n", "\n")
    assert result.returncode == 1, output
    assert "lib.t:4:9: error: match case result type mismatch\n        case _ => {\n        ^" in output, output
    assert "expected: Int\n    actual:   Unit" in output, output
    assert "lib.t:12:19: error: return type mismatch" in output, output
    assert "input.t:3:5: error: Variable 'x'" in output, output
    assert "expected: Int\n    actual:   String" in output, output
    assert "input.t:4:12: error: undefined name 'missing'\n    return missing;\n           ^" in output, output

    path.write_text("def main(): Int { val names = []; return 0; }", encoding="utf-8")
    result = subprocess.run([compiler, "--emit-ir", path], cwd=folder, capture_output=True, timeout=20)
    assert result.returncode == 1 and b"Failed to resolve type for array literal" in result.stderr, result.stderr
