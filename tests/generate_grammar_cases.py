import argparse
import itertools
import os
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SEEDS = {
    "hex": ("", "0x0B", 11),
    "binary": ("", "0b1101", 13),
    "reflect": ("""import macro std.reflect;
[@Derive(Reflect)]
struct Entry(id: Int, var label: String = "anon") { val version: Int = 1; }""",
                "EntryFieldCount() + EntryConstructorCount()", 5),
    "async": ("""async def fetch(): Int = 7
async def load(): Int { val v = await fetch(); return v; }""", "load()", 7),
}
STORES = {
    "super": ("""class Base(n: Int) { def read(): Int = n }
class Child(n: Int, extra: Int) extends Base {
    override def read(): Int = super.read() + extra
}""", "val item = new Child(seed, 1);", "item.read()", 1),
    "borrow": ("""class Cell(var n: Int) {}
def update(c: &mut Cell): Int { c.n += 2; return c.n; }""",
               "var item = new Cell(seed);", "update(&mut item)", 2),
    "tensor": ("", """val m = new Tensor<Int, 2, 2>(seed);
    val b = new Tensor<Int, 2>(3);
    val rows = addAxis(m, b, 0);""", "rows[1, 0]", 3),
    "option": ("", "val item: Option<Option<Int>> = Some(Some(seed));",
               "item match { case Some(Some(x)) if x > 0 => x + 4; case _ => 0; }", 4),
}
TRANSFORMS = {
    "generic": ("template<typename T> def identity(x: T): T = x", "identity<Int>(value)", 1),
    "macro": ("""macro twice { ($x:expr) => { ($x) * 2 }; }
macro scale { ($x:expr) => { twice!($x) }; }""", "scale!(value)", 2),
    "closure": ("def apply(f: () => Int): Int = f()", "apply([=]() -> { return value * 3; })", 3),
    "pipe": ("def timesFour(x: Int): Int = x * 4", "value >>| timesFour", 4),
}
BINDINGS = ("val", "var", "val_typed", "var_typed")
SINKS = ("direct", "loop", "branch", "match")
AXES = (tuple(SEEDS), tuple(STORES), tuple(TRANSFORMS), BINDINGS, SINKS)


def cases():
    rows = []
    for i, j, k in itertools.product(range(4), repeat=3):
        indices = (i, j, k, (i + j + k) % 4, (i + j + 2 * k) % 4)
        rows.append(tuple(axis[n] for axis, n in zip(AXES, indices)))
    for a, b in itertools.combinations(range(len(AXES)), 2):
        if {(r[a], r[b]) for r in rows} != set(itertools.product(AXES[a], AXES[b])):
            raise ValueError(f"Missing pair for axes {a}, {b}")
    if {r[:3] for r in rows} != set(itertools.product(*AXES[:3])):
        raise ValueError("Incomplete seed/storage/transform coverage")
    return rows


def render(row):
    seed, store, transform, binding, sink = row
    start, expr, base = SEEDS[seed] if seed else ("", "11", 11)
    storage, setup, read, delta = STORES[store] if store else ("", "", "seed", 0)
    op, call, factor = TRANSFORMS[transform] if transform else ("", "value", 1)
    kind = binding.split("_")[0]
    annotation = ": Int" if binding.endswith("_typed") else ""
    expected = (base + delta) * factor
    tail, output = {
        "direct": ("println(result);", expected),
        "loop": ("var total = 0; for (i <- 0 until 2) { total += result; } println(total);", 2 * expected),
        "branch": ("if (result > 0) { println(result + 2); } else { return 1; }", expected + 2),
        "match": ("println(result match { case 0 => 0; case x => x + 3; });", expected + 3),
    }[sink]
    preamble = "\n".join(s for s in (start, storage, op) if s)
    return f"""{preamble}
def main(): Int {{
    val seed = {expr};
    {setup}
    val value = {read};
    {kind} result{annotation} = {call};
    {tail}
    return 0;
}}
""", output


def check(compiler, row, directory):
    source = directory / "case.t"
    program, expected = render(row)
    source.write_text(program, encoding="utf-8")
    try:
        p = subprocess.run([compiler, "--run", source], cwd=ROOT, capture_output=True,
                           stdin=subprocess.DEVNULL, timeout=60, env=dict(os.environ, CSEC_CACHE=str(directory)))
    except subprocess.TimeoutExpired:
        return ("timeout", "")
    if p.returncode or p.stdout.strip() != str(expected).encode():
        symptom = f"exit={p.returncode}" if p.returncode else "wrong stdout"
        if b"error:" in p.stderr:
            symptom += " " + p.stderr.split(b"error:", 1)[1].partition(b"\n")[0].decode(errors="replace")
        return symptom, f"expected {expected}, got {p.stdout[:200]!r}, {p.stderr[:400]!r}"
    return None


def shrink(compiler, row, directory, symptom):
    for index, replacement in enumerate((None, None, None, "val", "direct")):
        if row[index] != replacement:
            simpler = row[:index] + (replacement,) + row[index + 1:]
            outcome = check(compiler, simpler, directory)
            if outcome and outcome[0] == symptom:
                row = simpler
    return row


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("native", type=Path)
    parser.add_argument("selfhost", type=Path)
    parser.add_argument("--case", choices=["-".join(row) for row in cases()])
    parser.add_argument("--failures", type=Path, default=ROOT / ".worklog" / "grammar-failures")
    args = parser.parse_args()
    rows = [tuple(args.case.split("-"))] if args.case else cases()
    failures = 0
    for name, compiler in (("native", args.native), ("selfhost", args.selfhost)):
        compiler = compiler.resolve(strict=True)
        for row in rows:
            with tempfile.TemporaryDirectory() as tmp:
                error = check(compiler, row, Path(tmp))
                if not error:
                    continue
                failures += 1
                case = "-".join(row)
                print(name, "--case", case, *error, flush=True)
                args.failures.mkdir(parents=True, exist_ok=True)
                reduced = shrink(compiler, row, Path(tmp), error[0])
                for suffix, example in (("", row), (".reduced", reduced)):
                    path = args.failures / f"{name}-{case}{suffix}.t"
                    program, expected = render(example)
                    path.write_text(program, encoding="utf-8")
                    path.with_suffix(".stdout").write_text(f"{expected}\n", encoding="utf-8")
    print(f"{len(rows)} combinations per driver, {failures} failures")
    return int(failures > 0)


if __name__ == "__main__":
    raise SystemExit(main())
