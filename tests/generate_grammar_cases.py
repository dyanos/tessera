import argparse
import itertools
import os
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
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
NUMERIC = {
    "plain": ("", lambda n: n),
    "wrap": ("Int(ui8(raw) + 250)", lambda n: (n + 250) % 256),
    "shift": ("Int((ui128(raw) << 75) >> 74)", lambda n: 2 * n),
    "divide": ("Int(i256(raw) * 7 / 3)", lambda n: n * 7 // 3),
}
INVALID = {
    "hexprefix": ("0x", "unknown token '0x'"),
    "operand": ("result + )", "Expected expression after '+'"),
    "unresolved": ("missing(result)", "Failed to resolve type for function call 'missing'"),
    "mismatch": ('"wrong"', "declared as 'Int' but initialized with 'String'"),
}


def cases(extended=False):
    rows = []
    axes = (*AXES, tuple(NUMERIC)) if extended else AXES
    for i, j, k in itertools.product(range(4), repeat=3):
        if extended:
            for binding, sink in itertools.product(range(4), repeat=2):
                indices = (i, j, k, binding, sink, (binding - i - j - k) % 4)
                rows.append(tuple(axis[n] for axis, n in zip(axes, indices)))
        else:
            indices = (i, j, k, (i + j + k) % 4, (i + j + 2 * k) % 4)
            rows.append(tuple(axis[n] for axis, n in zip(axes, indices)))
    for a, b in itertools.combinations(range(len(axes)), 2):
        if {(r[a], r[b]) for r in rows} != set(itertools.product(axes[a], axes[b])):
            raise ValueError(f"Missing pair for axes {a}, {b}")
    if {r[:3] for r in rows} != set(itertools.product(*AXES[:3])):
        raise ValueError("Incomplete seed/storage/transform coverage")
    if extended:
        if {r[:5] for r in rows} != set(itertools.product(*AXES)):
            raise ValueError("Incomplete five-axis coverage")
        if len({render(row)[0] for row in rows}) != len(rows):
            raise ValueError("Duplicate generated program")
        rows.extend((*row, "plain", mutation) for row in cases() for mutation in INVALID)
    return rows


def render(row):
    seed, store, transform, binding, sink = row[:5]
    start, expr, base = SEEDS[seed] if seed else ("", "11", 11)
    storage, setup, read, delta = STORES[store] if store else ("", "", "seed", 0)
    op, call, factor = TRANSFORMS[transform] if transform else ("", "value", 1)
    kind = binding.split("_")[0]
    annotation = ": Int" if binding.endswith("_typed") else ""
    conversion, convert = NUMERIC[row[5] if len(row) > 5 else "plain"]
    if conversion:
        setup += f"\n    val raw = {read};"
        read = conversion
    expected = convert(base + delta) * factor
    tail, output = {
        "direct": ("println(result);", expected),
        "loop": ("var total = 0; for (i <- 0 until 2) { total += result; } println(total);", 2 * expected),
        "branch": ("if (result >= 0) { println(result + 2); } else { return 1; }", expected + 2),
        "match": ("println(result match { case 0 => 0; case x => x + 3; });", expected + 3 if expected else 0),
    }[sink]
    if len(row) == 7:
        invalid, output = INVALID[row[6]]
        tail = f"val invalid: Int = {invalid};\n    {tail}"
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
        artifact = directory / "case.ll"
        artifact.unlink(missing_ok=True)
        command = ["--emit-ir", source, "-o", artifact] if len(row) == 7 else ["--run", source]
        p = subprocess.run([compiler, *command], cwd=ROOT, capture_output=True,
                           stdin=subprocess.DEVNULL, timeout=60, env=dict(os.environ, CSEC_CACHE=str(directory)))
    except subprocess.TimeoutExpired:
        return ("timeout", "")
    if len(row) == 7:
        if p.returncode == 1 and expected.encode() in p.stdout + p.stderr and not artifact.exists():
            return None
        return f"exit={p.returncode} IR={artifact.exists()}", f"expected {expected}, got {p.stderr[:400]!r}"
    if p.returncode or p.stdout.strip() != str(expected).encode():
        symptom = f"exit={p.returncode}" if p.returncode else "wrong stdout"
        if b"error:" in p.stderr:
            symptom += " " + p.stderr.split(b"error:", 1)[1].partition(b"\n")[0].decode(errors="replace")
        return symptom, f"expected {expected}, got {p.stdout[:200]!r}, {p.stderr[:400]!r}"
    return None


def shrink(compiler, row, directory, symptom):
    for index, replacement in enumerate((None, None, None, "val", "direct", "plain")[:len(row)]):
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
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--case")
    selection.add_argument("--all", action="store_true", help="1024 positive and 256 negative cases")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--failures", type=Path, default=ROOT / ".worklog" / "grammar-failures")
    args = parser.parse_args()
    rows = cases(args.all or args.case is not None)
    if args.case is not None:
        row = tuple(args.case.split("-"))
        if row not in rows and row not in cases():
            parser.error("unknown case")
        rows = [row]
    drivers = [("native", args.native.resolve(strict=True)), ("selfhost", args.selfhost.resolve(strict=True))]

    def run(task):
        (name, compiler), row = task
        with tempfile.TemporaryDirectory() as tmp:
            error = check(compiler, row, Path(tmp))
            if not error:
                return 0
            case = "-".join(row)
            print(name, "--case", case, *error, flush=True)
            args.failures.mkdir(parents=True, exist_ok=True)
            reduced = shrink(compiler, row, Path(tmp), error[0])
            for suffix, example in (("", row), (".reduced", reduced)):
                path = args.failures / f"{name}-{case}{suffix}.t"
                program, expected = render(example)
                path.write_text(program, encoding="utf-8")
                marker = ".diagnostic" if len(row) == 7 else ".stdout"
                path.with_suffix(marker).write_text(f"{expected}\n", encoding="utf-8")
            return 1

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        failures = sum(pool.map(run, itertools.product(drivers, rows)))
    print(f"{len(rows)} combinations per driver, {failures} failures")
    return int(failures > 0)


if __name__ == "__main__":
    raise SystemExit(main())
