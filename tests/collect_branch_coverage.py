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
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    sources = {TESTS / name for name in grammar_cases()}
    for suite in ("verify", "runtime_negative", "native", "metaprogramming", "grammar_inputs"):
        sources.update(p for p in (TESTS / suite).rglob("*") if p.suffix in {".t", ".csec"})
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        for i, row in enumerate(cases()):
            source = folder / f"combo{i}.t"
            source.write_text(render(row)[0], encoding="utf8")
            sources.add(source)
        def run(item):
            index, source = item
            env = dict(os.environ, LLVM_PROFILE_FILE=str(folder / "%4m.profraw"),
                       CSEC_CACHE=str(folder / f"cache{index}"))
            p = subprocess.run([binary, "--syntax-only", source], cwd=ROOT, env=env,
                               capture_output=True, timeout=60)
            if (p.returncode not in (0, 1) or b"Failed to load native runtime" in p.stdout + p.stderr
                    or (source.parent == folder and p.returncode)):
                raise RuntimeError((source, p.returncode, p.stderr[:300]))
            return p.returncode
        with ThreadPoolExecutor(4) as pool:
            errors = sum(pool.map(run, enumerate(sorted(sources))))
        print(f"Syntax probes {len(sources)}, rejected {errors}")
        args.profile.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([args.llvm_profdata, "merge", "-sparse", *folder.glob("*.profraw"),
                        "-o", args.profile], check=True)


if __name__ == "__main__":
    main()
