import argparse
import os
import subprocess
import tempfile
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor

from generate_grammar_cases import cases, render
from run_selfhost_parity import ROOT, TESTS, grammar_cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--llvm-profdata", default="llvm-profdata")
    parser.add_argument("--emit-ir", action="store_true")
    parser.add_argument("--extended", action="store_true")
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    sources = {TESTS / name for name in grammar_cases()}
    for suite in ("verify", "runtime_negative", "native", "metaprogramming", "grammar_inputs"):
        sources.update(p for p in (TESTS / suite).rglob("*") if p.suffix in {".t", ".csec"})
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        generated = {}
        for i, row in enumerate(cases(args.extended)):
            source = folder / f"combo{i}.t"
            text, expected = render(row)
            source.write_text(text, encoding="utf8")
            generated[source] = isinstance(expected, str)
            sources.add(source)
        def run(item):
            index, source = item
            env = dict(os.environ, LLVM_PROFILE_FILE=str(folder / "%4m.profraw"),
                       CSEC_CACHE=str(folder / f"cache{index}"))
            mode = ["--emit-ir", "-o", folder / f"{index}.ll"] if args.emit_ir else ["--syntax-only"]
            p = subprocess.run([binary, *mode, source], cwd=ROOT, env=env,
                               capture_output=True, timeout=60)
            if (p.returncode not in (0, 1) or b"Failed to load native runtime" in p.stdout + p.stderr
                    or (source in generated and (args.emit_ir or not generated[source])
                        and p.returncode != int(generated[source]))):
                raise RuntimeError((source, p.returncode, p.stderr[:300]))
            return p.returncode
        with ThreadPoolExecutor(4) as pool:
            errors = sum(pool.map(run, enumerate(sorted(sources))))
        print(f"Probes {len(sources)}, rejected {errors}")
        args.profile.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([args.llvm_profdata, "merge", "-sparse", *folder.glob("*.profraw"),
                        "-o", args.profile], check=True)


if __name__ == "__main__":
    main()
