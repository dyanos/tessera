import re
from collections import Counter
from pathlib import Path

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
    if problems:
        raise SystemExit("\n".join(problems))
    print(f"Grammar index: {len(rules)} productions, {len(words)} reserved spellings, {len(documented)} operators")


if __name__ == "__main__":
    check()
