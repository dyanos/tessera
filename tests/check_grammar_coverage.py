import re
from collections import Counter
from pathlib import Path

from run_extended_parity import RUNTIME_ERRORS, native_cases
from run_selfhost_parity import grammar_cases

ROOT = Path(__file__).resolve().parents[1]
DOCS = ROOT / "docs"
TESTS = ROOT / "tests"


def read(path):
    return path.read_text(encoding="utf-8-sig")


def resolve_fixture(section, name):
    if name.startswith("../tests/"):
        return DOCS / name
    if name.startswith("tests/"):
        return ROOT / name
    if "/" not in name:
        return TESTS / "grammar" / section / name
    if re.match(r"\d+_", name):
        return TESTS / "positive" / name
    return TESTS / name


def source_inventory(problems):
    cases = grammar_cases()
    direct = {TESTS / name for name in cases}
    extra = native_cases(True) | native_cases(False)
    extra.update(TESTS / "runtime_negative" / f"{name}.csec" for name in RUNTIME_ERRORS)
    for pattern in ("coverage/positive/*.t", "macros/expand/*.t", "verify/*.csec"):
        extra.update(TESTS.glob(pattern))
    extra.update(TESTS / name for name in ("script_engine.t", "frame_batch/batch.t", "hot_reload/app.t",
                                           "hot_reload/thread.t", "hot_reload/delta.csec"))
    sources = {path for path in TESTS.rglob("*") if path.suffix in (".csec", ".t") and path.is_file()}
    imported = set()
    roots = {TESTS / name for name, rejected in cases.items() if not rejected}
    roots.update(TESTS.glob("coverage/positive/*.t"))
    for path in roots:
        if not path.is_file():
            continue
        for relative in re.findall(r'^\s*import\s+(?:macro\s+)?"([^"]+)"', read(path), re.M):
            target = (path.parent / relative).resolve()
            if target in sources:
                imported.add(target)
    imported -= direct | extra
    for path in sorted(sources - direct - extra - imported):
        problems.append(f"No validation path for {path.relative_to(TESTS)}")
    for path in sorted((direct | extra) - sources):
        problems.append(f"Missing source {path.relative_to(TESTS)}")
    print(f"Test sources: {len(direct)} parity, {len(extra)} specialized, {len(imported)} imported")


def check():
    grammar = read(DOCS / "grammar.md")
    rules = Counter(re.findall(r"^([a-z][-a-z0-9/]*)\s*=", grammar, re.M))
    problems = [f"Duplicate rule {name}" for name, n in rules.items() if n > 1]
    mapped = set()
    for section in ("lexical", "declarations", "expressions", "coverage"):
        path = DOCS / f"grammar-{section}.md"
        for number, line in enumerate(read(path).splitlines(), 1):
            if not line.startswith("|"):
                continue
            _, names, evidence = line.split("|", 2)
            labels = set(re.findall(r"`([^`]+)`", names))
            if not labels.intersection(rules):
                continue
            fixtures = re.findall(r"(?:`|\()([\w./-]+\.(?:t|csec))(?=`|\))", evidence)
            if not fixtures:
                problems.append(f"{path.name}:{number} needs a fixture")
            for name in fixtures:
                if not resolve_fixture(section, name).is_file():
                    problems.append(f"{path.name}:{number} missing {name}")
            mapped.update(labels)
    problems.extend(f"No fixture mapping for {rule}" for rule in sorted(rules.keys() - mapped))
    lexer = read(ROOT / "src/lexer.cpp")

    def spellings(table):
        body = lexer.split(f"std::string {table}[] = {{", 1)[1].split("};", 1)[0]
        return set(re.findall(r'"([^"]+)"', re.sub(r"//.*", "", body)))

    words = set(grammar.split("**Reserved keywords**", 1)[1].split("```")[1].split())
    for word in sorted(words ^ spellings("kws")):
        problems.append(f"Keyword discrepancy: {word}")
    ops = grammar.split("### 1.3 Operators", 1)[1].split("```")[1]
    documented = set(re.findall(r"'([^']+)'", re.sub(r"\(\*.*?\*\)", "", ops).replace('"\'"', "")))
    if '"\'"' in ops:
        documented.add("'")
    implemented = {x.replace("\\\\", "\\") for x in spellings("ops")} - {"_"}
    implemented.update(re.findall(r'pair == "(&&|\|\|)"', lexer))
    for operator in sorted(implemented ^ documented):
        problems.append(f"Operator discrepancy: {operator}")
    source_inventory(problems)
    if problems:
        raise SystemExit("\n".join(problems))
    print(f"Grammar index: {len(rules)} productions, {len(words)} reserved spellings, {len(documented)} operators")


if __name__ == "__main__":
    check()
