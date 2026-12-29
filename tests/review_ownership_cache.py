from concurrent.futures import ThreadPoolExecutor
import os
import subprocess
import sys
import tempfile
from pathlib import Path


compiler = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    source = root / "main.t"
    cache = root / "macro % \uce90\uc2dc"
    env = dict(os.environ, CSEC_CACHE=str(cache))

    def check(code, status=0, error=""):
        source.write_text(code, encoding="utf-8")
        args = ["--emit-ir", "-o", root / "main.ll"] if error else ["--run"]
        result = subprocess.run([compiler, *args, source], capture_output=True, env=env, timeout=30)
        if result.returncode != status or error.encode() not in result.stdout + result.stderr:
            raise AssertionError((code, result))

    loop = """def consume(value: box Int): Boolean = true
def main(): Int {
    val b: box Int = 5;
    var i = 0;
    while (consume(<- b)) { BODY }
    return 0;
}"""
    check(loop.replace("BODY", "i = i + 1; if (i == 2) { break; }"), 1, "moved inside a while condition")
    check(loop.replace("BODY", "break;"))
    match = """def consume(value: box Int): Int = 1
def choose(n: Int): Int {
    val b: box Int = 5;
    n match { case 1 => return consume(<- b); case _ => return consume(<- b); }
}
def main(): Int = choose(1) + choose(2) - 2"""
    check(match)
    check(match.replace("return consume(<- b); case _ => return consume(<- b); }",
                        "consume(<- b); case _ => 0; } return consume(<- b);"), 1, "use of moved value")

    (root / "m.t").write_text('''import std.macro;
import "helper.t";
[@Macro]
def answer(input: TokenStream): TokenStream = tokens().int(helper())''', encoding="utf-8")
    (root / "helper.t").write_text('import "inner.t";\ndef helper(): Int = inner()', encoding="utf-8")
    (root / "typed.t").write_text("typed macro requireInt(x) { require type(x) == Int; }", encoding="utf-8")
    (root / "inner.t").write_text("def inner(): Int = 1", encoding="utf-8")
    env["CSEC_CACHE"] = str(source)
    check('import macro "typed.t";\ndef main(): Int { requireInt!(7); return 0; }')
    check('import macro "m.t";\ndef main(): Int = answer!(a)', 1, "cannot create macro cache")
    env["CSEC_CACHE"] = str(cache)
    for value in (4, 5):
        (root / "inner.t").write_text(f"def inner(): Int = {value}", encoding="utf-8")
        check('import macro "m.t";\ndef main(): Int = answer!(a)', value)

    (root / "inner.t").write_text("def inner(): Int = 7", encoding="utf-8")
    source.write_text('import macro "m.t";\ndef main(): Int = answer!(a)', encoding="utf-8")

    def parallel_compile(index):
        ir = root / f"parallel-{index}.ll"
        result = subprocess.run([compiler, "--emit-ir", source, "-o", ir], env=env,
                                capture_output=True, timeout=60)
        if result.returncode:
            raise AssertionError((result.returncode, result.stdout, result.stderr))
        return ir.read_bytes()

    with ThreadPoolExecutor(max_workers=4) as workers:
        if len(set(workers.map(parallel_compile, range(4)))) != 1:
            raise AssertionError("concurrent macro compilation changed IR")
    before = set(cache.iterdir())
    if len(before) != 3 or any(item.suffix != ".ll" for item in before):
        raise AssertionError(f"unexpected macro cache files {before}")
    (root / "inner.t").write_text("def inner(): Int = bad_name", encoding="utf-8")
    check('import macro "m.t";\ndef main(): Int = answer!(a)', 1, "building macro module")
    if set(cache.iterdir()) != before:
        raise AssertionError("failed compilation left macro cache files")
