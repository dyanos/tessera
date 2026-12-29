import argparse
import csv
import ctypes
import os
import re
import tempfile
from collections import Counter, defaultdict
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DECLARATION = re.compile(r"^\s*(\[@Intrinsic\]\s*)?external\s+def\s+(\w+)\s*\(")
EXPORT = re.compile(r'^(?:extern "C" )?CSEC_NATIVE_API\s+[^()]+?\b(\w+)\s*\(')
GAME = re.compile(r"^API\s+\w+\s+(\w+)\s*\(")
MACRO = re.compile(r'\{"(tess_ts_\w+)",\s*reinterpret_cast<void\*>')
REFERENCE = re.compile(r'\b(\w+)\s*\(|"(csec_\w+|tess_ts_\w+)"')


def lines(paths):
    for path in sorted(paths):
        for i, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
            yield f"{path.relative_to(ROOT).as_posix()}:{i}", line


def inventory():
    src = ROOT / "src"
    std = list((ROOT / "lib/std").rglob("*.csec"))
    bindings = {}
    declarations = defaultdict(list)
    callers = defaultdict(list)
    runtime = [src / "NativeRuntime.h", *src.glob("native_runtime/*.inc")]
    for paths, pattern, provider in [
        (runtime, EXPORT, "System.Native"),
        ([ROOT / "native/game/game.c"], GAME, "game"),
        ([src / "macro_proc.cpp"], MACRO, "macro JIT"),
    ]:
        for location, line in lines(paths):
            if match := pattern.search(line):
                bindings.setdefault(match[1], (provider, location))

    for location, line in lines(std):
        if match := DECLARATION.match(line):
            name = match[2]
            declarations[name].append(location)
            if match[1]:
                bindings[name] = ("intrinsic", "")
        elif re.search(r"\bexternal\s+def\b", line.partition("//")[0]):
            raise ValueError(f"Unrecognized declaration at {location}")

    sources = std + list(src.glob("*.cpp")) + list((ROOT / "selfhost/src").glob("*.csec"))
    names = bindings.keys() | declarations.keys()
    for location, line in lines(sources):
        if DECLARATION.match(line):
            continue
        for match in REFERENCE.finditer(line.partition("//")[0]):
            name = match[1] or match[2]
            if name in names and (not callers[name] or callers[name][-1] != location):
                callers[name].append(location)

    for name in sorted(names):
        provider, binding = bindings.get(name, ("unresolved", ""))
        yield name, provider, binding, ";".join(declarations[name]), ";".join(callers[name])


def check_llvm_helpers(library):
    generate = library.csec_llvm_lexer_helper_definition
    generate.argtypes = [ctypes.c_char_p]
    generate.restype = ctypes.c_void_p
    release = library.csec_free
    release.argtypes = [ctypes.c_void_p]
    release.restype = None
    original = Path.cwd()
    with tempfile.TemporaryDirectory() as folder:
        try:
            os.chdir(folder)
            trace = Path("selfhost/last_llvm_helper.txt")
            trace.parent.mkdir()
            trace.write_bytes(b"preserve")
            for name in (b"kindIdentifier", b"generateIRAssignment", b"llvmCallArgumentValue",
                         b"llvmBlockEndsWithTopLevelReturn"):
                result = generate(name)
                try:
                    if not result or b"@" + name + b"(" not in ctypes.string_at(result):
                        raise RuntimeError(f"Incorrect LLVM helper for {name!r}")
                finally:
                    release(result)
            if trace.read_bytes() != b"preserve" or set(Path().rglob("*")) != {trace.parent, trace}:
                raise RuntimeError("LLVM helper generation modified the working directory")
        finally:
            os.chdir(original)


def main():
    parser = argparse.ArgumentParser(description="Map Tessera standard library bindings and source references.")
    parser.add_argument("--csv", type=Path)
    parser.add_argument("--library", type=Path, help="Check exports against a built System.Native library")
    args = parser.parse_args()
    rows = list(inventory())
    if args.csv:
        with args.csv.open("w", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream)
            writer.writerow(["symbol", "provider", "binding", "std_declarations", "references"])
            writer.writerows(rows)
    counts = Counter(provider for _, provider, _, decl, _ in rows if decl)
    print("std declarations:", sum(decl.count(";") + 1 for _, _, _, decl, _ in rows if decl))
    print("std symbols:", sum(counts.values()), dict(sorted(counts.items())))
    symbols = [name for name, provider, *_ in rows if provider == "System.Native"]
    print("System.Native symbols:", len(symbols))
    missing = [name for name, provider, *_ in rows if provider == "unresolved"]
    if args.library:
        library = ctypes.CDLL(str(args.library.resolve(strict=True)))
        missing.extend(name for name in symbols if not hasattr(library, name))
    if missing:
        raise SystemExit("Missing bindings: " + ", ".join(missing))
    if args.library:
        check_llvm_helpers(library)


if __name__ == "__main__":
    main()
