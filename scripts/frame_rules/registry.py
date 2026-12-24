import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROOFS = ROOT / "proofs/frame"
TESTS = ROOT / "tests/frame_rules"
LEAN = ["Frame.lean", "Main.lean", "lakefile.toml", "lean-toolchain"]
SUITES = ("regression", "holdout")
VERDICTS = ("NO_WRITE", "MAY_WRITE", "UNKNOWN")


class Rejected(ValueError):
    pass


def require(ok, reason):
    if not ok:
        raise Rejected(reason)


def encode(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), allow_nan=False)


def digest(obj):
    return hashlib.sha256(encode(obj).encode()).hexdigest()


def hash_file(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def read(path):
    require(path.is_file(), f"missing {path.name}")
    return json.loads(path.read_text(encoding="utf-8"))


def save(path, data):
    with tempfile.NamedTemporaryFile("w", dir=path.parent, delete=False, encoding="utf-8") as out:
        out.write(encode(data))
    os.replace(out.name, path)


def run(command, cwd, text="", allowed=(0,)):
    result = subprocess.run(command, cwd=cwd, input=text, capture_output=True,
                            text=True, encoding="utf-8", errors="replace", timeout=180)
    require(result.returncode in allowed, f"{command[0]} refused input: " +
            (result.stdout + result.stderr)[-1600:])
    return result.stdout


def trusted_inputs():
    paths = [PROOFS / name for name in LEAN] + [Path(__file__), HERE / "Replay.lean"]
    paths.extend(TESTS / (suite + ".json") for suite in SUITES)
    return {p.name: hash_file(p) for p in paths}


def seal(store):
    stamps = trusted_inputs()
    version = run(["lean", "--version"], ROOT).strip()
    require("version 4.19.0," in version, "expected Lean 4.19.0")
    with tempfile.TemporaryDirectory() as tmp:
        build = Path(tmp)
        for name in LEAN:
            shutil.copyfile(PROOFS / name, build / name)
        shutil.copyfile(HERE / "Replay.lean", build / "Replay.lean")
        for source in build.iterdir():
            require(hash_file(source) == stamps[source.name], "changed while copying")
            if source.suffix == ".lean":
                require(not re.search(r"\b(sorry|admit|axiom)\b", source.read_text(encoding="utf-8")),
                        "unchecked proof")
        run(["lake", "build", "framecheck"], build)
        proof = run(["lake", "env", "lean", "Replay.lean"], build)
        for name in ("Frame.sound", "Replay.sound"):
            require(f"'{name}' depends on axioms: [propext]" in proof.splitlines(), "unexpected axioms")
        binary = build / ".lake/build/bin" / ("framecheck.exe" if os.name == "nt" else "framecheck")
        require(trusted_inputs() == stamps, "trusted files changed")
        store.mkdir(parents=True)
        shutil.copy2(binary, store / "checker.exe")
        save(store / "seal.json", dict(schema="F1", lean=version, inputs=stamps,
                                      checker=hash_file(binary), proof=proof))


def dependencies(source):
    pending, seen = [source], {}
    while pending:
        path = pending.pop()
        if str(path) in seen:
            continue
        raw = path.read_bytes()
        seen[str(path)] = hashlib.sha256(raw).hexdigest()
        for line in raw.decode("utf-8-sig").splitlines():
            line = line.strip()
            if not line.startswith("import"):
                continue
            match = re.fullmatch(r'import\s+"([A-Za-z0-9_./-]+\.(?:t|csec))"\s*;?', line)
            require(match and not Path(match[1]).is_absolute(), "ambiguous or unsupported import")
            target = path.parent / match[1]
            require(target.is_file() and target.resolve() == target.absolute(),
                    "missing or indirect dependency")
            pending.append(target)
    return seen


def fixture(status, tokens):
    return f"F1 0 0 {len(tokens.split())} {status} {tokens} | {tokens}"


class Registry:
    def __init__(self, store, compiler, source, flags):
        self.store = store.resolve()
        self.checker = self.store / "checker.exe"
        self.compiler = compiler.resolve()
        self.source = source.resolve()
        require(all(f in ("--verify-wrap", "--verify-overflow") for f in flags), "unsupported option")
        self.flags = flags
        self.head = self.store / "active.json"

    def stamp(self):
        stamp = read(self.store / "seal.json")
        require(stamp["schema"] == "F1" and stamp["inputs"] == trusted_inputs() and
                stamp["checker"] == hash_file(self.checker), "stale checker or proof")
        return digest(stamp)

    def inputs(self):
        return dict(source=str(self.source), files=dependencies(self.source), seal=self.stamp(),
                    compiler=hash_file(self.compiler), flags=self.flags, schema="F1")

    def proposal(self):
        return dict(schema="F1", seal=self.stamp(), proof="Replay.sound",
                    table={k: k for k in VERDICTS}, reason="Reuse Lean-checked F1 summaries.",
                    counterexample="w:0")

    def extract(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "summaries"
            command = [self.compiler, "--verify", "--audit-frame", *self.flags,
                       "--frame-ir", output, self.source]
            log = run(command, ROOT, allowed=(0, 1))
            require(output.is_file() and "verify:" in log, f"no verified input: {log[-600:]}")
            return output.read_text(encoding="utf-8").splitlines()

    def check(self, rows):
        require(rows, "empty IR")
        expected = []
        for row in rows:
            fields = row.split()
            require(len(fields) >= 8 and fields[0] == "F1" and fields[4] in VERDICTS, "invalid F1")
            expected.append(f"OK {fields[1]} {fields[2]} {fields[4]}")
        output = run([self.checker], self.store, "\n".join(rows) + "\n")
        require(output.splitlines() == expected, "checker mismatch")
        return [row.split()[4] for row in rows]

    def evaluate(self, candidate, previous):
        spec = self.proposal()
        require(isinstance(candidate, dict) and candidate.keys() == spec.keys() and
                all(candidate[k] == spec[k] for k in ("schema", "seal", "proof")), "invalid proof stamp")
        table = candidate["table"]
        require(isinstance(table, dict) and table.keys() == spec["table"].keys() and
                all(v in VERDICTS for v in table.values()), "invalid rule table")
        require(isinstance(candidate["reason"], str) and candidate["reason"].strip(), "missing reason")
        witness = candidate["counterexample"]
        require(isinstance(witness, str) and 0 < len(witness) <= 2048 and
                re.fullmatch(r"[0-9:;swcb ]+", witness), "invalid counterexample")
        self.check([fixture("MAY_WRITE", witness)])
        scores = {}
        for suite in SUITES:
            cases = read(TESTS / (suite + ".json"))
            statuses = self.check([fixture(*case) for case in cases])
            before = [previous[s] for s in statuses]
            after = [table[s] for s in statuses]
            for (truth, tokens), old, new in zip(cases, before, after):
                require(new in ("UNKNOWN", truth), f"counterexample {tokens}: {truth} became {new}")
                require(old == "UNKNOWN" or old == new, "regression")
            require(after.count("UNKNOWN") < before.count("UNKNOWN"), "no improvement")
            false = sum(s != "NO_WRITE" and a == "NO_WRITE" for s, a in zip(statuses, after))
            scores[suite] = dict(total=len(after), unknown=after.count("UNKNOWN"), false_no_write=false)
        require(all(table[s] in ("UNKNOWN", s) for s in VERDICTS), "outside Replay.sound")
        return scores

    def history(self):
        entries = read(self.head)
        require(entries and all(digest(item["data"]) == item["key"] for item in entries),
                "invalid history")
        require(entries[-1]["data"]["inputs"] == self.inputs(), "stale summary")
        return entries

    @staticmethod
    def report(item):
        data = item["data"]
        return dict(key=item["key"], results=data["results"], rows=data["rows"], **data["scores"])

    def register(self, candidate, rows=None):
        native = rows is None
        inputs = self.inputs()
        entries = self.history() if self.head.exists() else []
        old = entries[-1]["data"] if entries else None
        require(not old or old["native"] == native, "IR provenance changed")
        previous = old["candidate"]["table"] if old else dict.fromkeys(VERDICTS, "UNKNOWN")
        scores = self.evaluate(candidate, previous)
        if rows is None:
            rows = self.extract()
        require(not old or rows == old["rows"], "different IR")
        statuses = self.check(rows)
        results = [candidate["table"][s] for s in statuses]
        require(results.count("UNKNOWN") < sum(previous[s] == "UNKNOWN" for s in statuses),
                "no target improvement")
        require(inputs == self.inputs(), "inputs changed")
        data = dict(inputs=inputs, candidate=candidate, scores=scores, rows=rows, results=results,
                    native=native)
        entries.append(dict(key=digest(data), data=data))
        save(self.head, entries)
        return self.report(entries[-1])

    def suggest(self, rows=None):
        rule = self.proposal()
        old = self.history()[-1]["data"] if self.head.exists() else None
        rows = self.extract() if rows is None else rows
        require(not old or old["rows"] == rows, "different IR")
        statuses = self.check(rows)
        unknown = []
        for row, status in zip(rows, statuses):
            if status == "UNKNOWN":
                fields = row.split()
                require("u" in fields[5:fields.index("|")], "unrecognized UNKNOWN")
                unknown.append(f"F1 {fields[1]} {fields[2]} 1 UNKNOWN u | u")
        if unknown:
            self.check(unknown)
        table = old["candidate"]["table"].copy() if old else dict.fromkeys(VERDICTS, "UNKNOWN")
        for status in ("NO_WRITE", "MAY_WRITE"):
            if status in statuses and table[status] == "UNKNOWN":
                table[status] = status
                rule["table"] = table
                rule["reason"] = f"Reuse {statuses.count(status)} checked {status} summaries."
                return dict(unknown=unknown, rule=rule)
        return dict(unknown=unknown, rule=None)

    def lookup(self, native=False):
        item = self.history()[-1]
        require(not native or item["data"]["native"], "expected compiler-produced IR")
        return self.report(item)

    def rollback(self):
        entries = self.history()
        require(len(entries) > 1, "no previous rule")
        require(entries[-2]["data"]["inputs"] == self.inputs(), "stale predecessor")
        save(self.head, entries[:-1])
        return self.report(entries[-2])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("seal", "proposal", "suggest", "register", "lookup", "rollback"))
    parser.add_argument("store", type=Path)
    parser.add_argument("--source", type=Path)
    parser.add_argument("--compiler", type=Path, default=os.getenv("TESS"))
    parser.add_argument("--verify-wrap", action="store_true")
    parser.add_argument("--verify-overflow", action="store_true")
    args = parser.parse_args()
    if args.action == "seal":
        seal(args.store)
        return
    if not args.compiler or not args.source:
        parser.error("provide --source and --compiler or TESS")
    flags = (["--verify-wrap"] if args.verify_wrap else []) + (["--verify-overflow"] if args.verify_overflow else [])
    db = Registry(args.store, args.compiler, args.source, flags)
    if args.action == "register":
        candidate = sys.stdin.buffer.read(16385)
        require(len(candidate) <= 16384, "oversized proposal")
        value = db.register(json.loads(candidate))
    elif args.action in ("lookup", "rollback"):
        value = db.lookup(native=True)
        if args.action == "rollback":
            value = db.rollback()
    else:
        value = getattr(db, args.action)()
    print(encode(value))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as e:
        sys.exit(f"rejected: {e}")
