import argparse
import json
import os
import subprocess
import tempfile
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor

from generate_grammar_cases import cases, render
from run_selfhost_parity import ROOT, TESTS, check_expansion, emission_error, grammar_cases


def coverage_cases(folder, emit_ir):
    suite = TESTS / "coverage"
    expected = {source: None for source in (suite / "positive").glob("*.t")}
    for phase in ("syntax", "semantic", "diagnostics"):
        records = json.loads((suite / f"{phase}.json").read_text(encoding="utf8"))
        for name, record in records.items():
            source = folder / f"{phase}_{name}.t"
            source.write_text(record["source"] + "\n", encoding="utf8")
            expected[source] = record["diagnostic"] if emit_ir or phase == "syntax" else None
    for name, sequence in {
        "orphan": "80", "overlong_two": "c0 80", "overlong_three": "e0 9f bf",
        "surrogate": "ed a0 80", "overlong_four": "f0 8f bf bf", "out_of_range": "f4 90 80 80",
        "invalid_lead": "f5 80 80 80", "bad_continuation": "e2 88 61", "truncated": "f0 90",
    }.items():
        source = folder / f"utf8_{name}.t"
        prefix = b"val " if name == "orphan" else b"val x"
        source.write_bytes(prefix + bytes.fromhex(sequence) + (b"" if name == "truncated" else b" = 1;"))
        expected[source] = "Lexing failed: unknown token"
    for name, suffix in (
        ("dollar", "$"), ("interpolation", "${42"), ("block", "${42 /*"),
        ("char", "${1 + '"), ("colon", "${42:"), ("format", "${42:4d"),
    ):
        source = folder / f"eof_{name}.t"
        source.write_bytes(b'val a = "' + suffix.encode())
        expected[source] = "Lexing failed: unknown token"
    for name, prefix in (("plain", ""), ("lower", "u"), ("upper", "U")):
        source = folder / f"eof_escape_{name}.t"
        source.write_bytes(b'val a = ' + prefix.encode() + b'"abc\\')
        expected[source] = f"""Lexing failed: unknown token '{prefix}"' at line 1, column 9"""
    source = folder / "eof_nested_quote.t"
    source.write_bytes(b'val a = "${42 + "abc\\')
    expected[source] = "Expected expression"
    source = folder / "eof_line_comment.t"
    source.write_bytes(b'def main(): Int { val s = "${"; return s.length - 2; } // $')
    expected[source] = None
    return expected


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--llvm-profdata", default="llvm-profdata")
    parser.add_argument("--frontend-tests", type=Path)
    parser.add_argument("--emit-ir", action="store_true")
    parser.add_argument("--extended", action="store_true")
    parser.add_argument("--baseline", action="store_true", help="omit targeted probes and macro expansion")
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    grammar = {TESTS / name: expected for name, expected in grammar_cases().items()}
    sources = set(grammar)
    for suite in ("verify", "runtime_negative", "native", "metaprogramming", "grammar_inputs"):
        sources.update(p for p in (TESTS / suite).rglob("*") if p.suffix in {".t", ".csec"})
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        targeted = {} if args.baseline else coverage_cases(folder, args.emit_ir)
        sources.update(targeted)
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
            artifact = folder / f"{index}.ll"
            mode = ["--emit-ir", "-o", artifact] if args.emit_ir else ["--syntax-only"]
            timeout = 300 if source.name == "26_http_openai_local.csec" else 60
            p = subprocess.run([binary, *mode, source], cwd=ROOT, env=env,
                               input=b"", capture_output=True, timeout=timeout)
            if (p.returncode not in (0, 1) or b"Failed to load native runtime" in p.stdout + p.stderr
                    or (source in generated and (args.emit_ir or not generated[source])
                        and p.returncode != int(generated[source]))):
                raise RuntimeError((source, p.returncode, p.stderr[:300]))
            if args.emit_ir and source in grammar and not source.name.endswith(".parse.t"):
                problem = emission_error(source.relative_to(TESTS).as_posix(), p, artifact, grammar[source])
                if problem:
                    raise RuntimeError((source, problem))
            if source in targeted:
                diagnostic = targeted[source]
                if p.returncode != int(diagnostic is not None) or (
                        diagnostic and diagnostic.encode() not in p.stdout + p.stderr):
                    raise RuntimeError((source, diagnostic, p.returncode, p.stdout[:300], p.stderr[:300]))
                if args.emit_ir and diagnostic and artifact.exists():
                    raise RuntimeError(f"Unexpected IR for {source.name}")
                if args.emit_ir and not diagnostic:
                    if not artifact.is_file() or not artifact.stat().st_size:
                        raise RuntimeError(f"Missing IR for {source.name}")
                    executed = subprocess.run([binary, "--run-ir", artifact], cwd=folder,
                                              env=dict(env, LLVM_PROFILE_FILE=str(folder / f"{index}.run")),
                                              input=b"", capture_output=True, timeout=60)
                    if executed.returncode:
                        raise RuntimeError((source, executed.returncode, executed.stderr[:300]))
            return p.returncode
        with ThreadPoolExecutor(4) as pool:
            errors = sum(pool.map(run, enumerate(sorted(sources))))
        expansions = [] if args.baseline else sorted((TESTS / "macros/expand").glob("*.t"))
        for source in expansions:
            env = dict(os.environ, LLVM_PROFILE_FILE=str(folder / "%4m.profraw"),
                       CSEC_CACHE=str(folder / "cache-expand"))
            check_expansion(source, subprocess.run([binary, "--expand", source], cwd=ROOT, env=env,
                                                   input=b"", capture_output=True, timeout=60))
        if args.frontend_tests:
            env = dict(os.environ, LLVM_PROFILE_FILE=str(folder / "frontend.profraw"),
                       CSEC_CACHE=str(folder / "cache-unit"))
            subprocess.run([args.frontend_tests.resolve(strict=True)], cwd=ROOT, env=env, check=True, timeout=90)
            if not (folder / "frontend.profraw").is_file():
                raise RuntimeError("Missing frontend unit profile")
        print(f"Probes {len(sources)}, rejected {errors}, macro expansions {len(expansions)}")
        args.profile.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([args.llvm_profdata, "merge", "-sparse", *folder.glob("*.profraw"),
                        "-o", args.profile], check=True)


if __name__ == "__main__":
    main()
