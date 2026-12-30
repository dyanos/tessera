#!/bin/sh
# Cross-platform test runner (Linux, macOS, and Git Bash on Windows).
#
#   tests/run_suite.sh [path/to/tess]
#
# 1. fixtures: every tests/{positive,semantic_positive,stdlib,selfhost_concurrency} program is compiled
#    with --emit-ir and run with --run-ir; the pair of exit codes must match tests/expected_results.txt.
# 2. verify: tests/verify/*.csec through `tess --verify` must print their .expected diagnostics
#    (skipped when tess was built without Z3).
# 3. self-host: tests/selfhost_concurrency/*.csec compiled by the self-hosted compiler must exit 42.
# 4. rejected: every tests/semantic_negative/*.csec must fail to compile (--emit-ir exits non-zero).
# 5. debug info: tests/positive/14_language/*.csec compile with -g (valid debug metadata).
#
# Set UPDATE=1 to rewrite tests/expected_results.txt from this run (per-OS overrides:
# tests/expected_results.<os>.txt, e.g. Darwin, where OpenMP is unavailable; see below).
set -u
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
compiler="${1:-}"
if [ -z "$compiler" ]; then
  for candidate in x64/Debug/tess.exe x64/Release/tess.exe Debug/tess Release/tess; do
    if [ -x "$candidate" ]; then compiler="$candidate"; break; fi
  done
fi
[ -n "$compiler" ] && [ -x "$compiler" ] || { echo "tess not found; pass its path" >&2; exit 2; }

if command -v timeout >/dev/null 2>&1; then limit="timeout"
elif command -v gtimeout >/dev/null 2>&1; then limit="gtimeout"
else limit=""; fi
run_limited() {  # seconds, command...
  seconds="$1"; shift
  if [ -n "$limit" ]; then "$limit" "$seconds" "$@"; else "$@"; fi
}

work="$(mktemp -d 2>/dev/null || mktemp -d -t tessera)"
trap 'rm -rf "$work"' EXIT
failures=0
python_cmd=python3
if ! python3 --version >/dev/null 2>&1; then python_cmd=python; fi
for test in tests/compiler_session.py tests/review_front.py tests/review_ownership_cache.py tests/review_call_resolution.py; do
  "$python_cmd" "$test" "$compiler" || failures=$((failures + 1))
done
for selfhost in "$(dirname "$compiler")/tess-selfhost-stage2" "$(dirname "$compiler")/tess-selfhost"; do
  if [ -x "$selfhost.exe" ]; then selfhost="$selfhost.exe"; fi
  if [ -x "$selfhost" ]; then
    "$python_cmd" tests/review_self.py "$selfhost" || failures=$((failures + 1))
    break
  fi
done

# ---- 1. fixtures ----
results="$work/results.txt"
: > "$results"
find tests/positive tests/semantic_positive tests/stdlib tests/selfhost_concurrency -name '*.csec' | LC_ALL=C sort | while read -r f; do
  out="$work/fixture.ll"
  rm -f "$out"
  run_limited 120 "$compiler" --emit-ir -o "$out" "$f" > "$work/emit.txt" 2>&1 < /dev/null
  e=$?
  r=NA
  if [ "$e" -eq 0 ] && [ -f "$out" ]; then
    run_limited 60 "$compiler" --run-ir "$out" > "$work/run.txt" 2>&1 < /dev/null
    r=$?
  fi
  echo "$f $e $r" >> "$results"
done
# Platform-dependent results (e.g. no OpenMP with Apple clang) live in
# tests/expected_results.<os>.txt as full "path emit run" lines that replace the generic ones. <os> is
# `uname -s` (Darwin, Linux), or Windows for Git Bash/MSYS, where a negative exit code reads as 127.
expected="$work/expected_results.txt"
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) os=Windows ;;
  *) os="$(uname -s)" ;;
esac
overrides="tests/expected_results.$os.txt"
if [ -f "$overrides" ]; then
  awk '{ sub(/\r$/, "") } NR == FNR { o[$1] = $0; next } ($1 in o) { print o[$1]; next } { print }' \
    "$overrides" tests/expected_results.txt > "$expected"
else
  # A Windows checkout (core.autocrlf) has CRLF line endings; compare without them.
  tr -d '\r' < tests/expected_results.txt > "$expected"
fi
if [ "${UPDATE:-0}" = "1" ]; then
  cp "$results" tests/expected_results.txt
  echo "fixtures: wrote tests/expected_results.txt"
else
  if diff -u "$expected" "$results" > "$work/fixtures.diff"; then
    echo "fixtures: $(wc -l < "$results" | tr -d ' ') matched"
  else
    echo "fixtures: MISMATCH (expected vs actual)"
    grep '^[-+]tests' "$work/fixtures.diff"
    failures=$((failures + 1))
  fi
fi

# ---- 4. rejected programs ----
rejected_ok=0; rejected_bad=0
for f in tests/semantic_negative/*.csec; do
  if run_limited 120 "$compiler" --emit-ir -o "$work/rejected.ll" "$f" > /dev/null 2>&1 < /dev/null; then
    echo "  accepted but should be rejected: $f"
    rejected_bad=$((rejected_bad + 1))
  else
    rejected_ok=$((rejected_ok + 1))
  fi
done
echo "rejected: $rejected_ok rejected, $rejected_bad wrongly accepted"
[ "$rejected_bad" -eq 0 ] || failures=$((failures + 1))

# ---- 5. debug info ----
debug_bad=0
for f in tests/positive/14_language/*.csec; do
  if ! run_limited 120 "$compiler" -g --emit-ir -o "$work/debug.ll" "$f" > /dev/null 2>&1 < /dev/null; then
    echo "  -g failed: $f"
    debug_bad=$((debug_bad + 1))
  fi
done
echo "debug info: $debug_bad failure(s)"
[ "$debug_bad" -eq 0 ] || failures=$((failures + 1))

"$python_cmd" tests/forall_fusion.py "$compiler" || failures=$((failures + 1))

# ---- 2. verify ----
if "$compiler" --verify tests/verify/04_wrap_mode.csec 2>&1 | grep -q "built without Z3"; then
  "$python_cmd" tests/review_ir.py "$compiler" --skip-verify || failures=$((failures + 1))
  echo "verify: skipped (tess was built without Z3)"
else
  for test in tests/test_function_metadata.py tests/metadata_behavior.py; do
    TESS="$compiler" "$python_cmd" "$test" || failures=$((failures + 1))
  done
  for test in tests/dispatch.py tests/dispatch_domains.py tests/review_ir.py tests/verify_tensor_shapes.py; do
    "$python_cmd" "$test" "$compiler" || failures=$((failures + 1))
  done
  passed=0; failed=0
  for f in tests/verify/*.csec; do
    flags="$(tr -d '\r' < "$f" | sed -n 's#^// verify-flags:[[:space:]]*##p' | head -n 1)"
    [ -n "$flags" ] || flags="--verify"
    # shellcheck disable=SC2086
    run_limited 300 "$compiler" $flags "$f" 2>&1 | tr -d '\r' |
      grep -v -e '^get current directory' -e '^Parsing completed' -e '^    ' > "$work/actual.txt"
    tr -d '\r' < "${f%.csec}.expected" | sed '1s/^\xEF\xBB\xBF//' > "$work/expected.txt"
    if diff -q "$work/expected.txt" "$work/actual.txt" > /dev/null; then
      passed=$((passed + 1))
    else
      failed=$((failed + 1))
      echo "verify: FAIL $f"
      diff -u "$work/expected.txt" "$work/actual.txt"
    fi
  done
  echo "verify: $passed passed, $failed failed"
  [ "$failed" -eq 0 ] || failures=$((failures + 1))
fi

# ---- 3. self-host ----
passed=0; failed=0
stage="$work/compiler.ll"
run_limited 300 "$compiler" --emit-ir selfhost/src/compiler.csec -o "$stage" || exit 1
for f in tests/selfhost_concurrency/*.csec tests/positive/14_language/244_partial_types.csec; do
  out="$work/selfhost.ll"
  rm -f "$out"
  run_limited 300 "$compiler" --run-ir "$stage" -- "$f" "$out" llvm > /dev/null 2>&1 < /dev/null
  emitted=$?
  code=NA
  if [ "$emitted" -eq 0 ] && [ -s "$out" ]; then
    run_limited 60 "$compiler" --run-ir "$out" > /dev/null 2>&1 < /dev/null
    code=$?
  fi
  if [ "$code" = "42" ]; then passed=$((passed + 1)); else failed=$((failed + 1)); echo "self-host: FAIL $f (exit $code)"; fi
done
for f in tests/semantic_negative/partial_*.csec; do
  out="$work/selfhost.ll"
  rm -f "$out"
  run_limited 300 "$compiler" --run-ir "$stage" -- "$f" "$out" llvm > /dev/null 2>&1 < /dev/null
  code=$?
  if [ "$code" -eq 1 ] && [ ! -e "$out" ]; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    echo "self-host: expected rejection of $f (exit $code)"
  fi
done
echo "self-host: $passed passed, $failed failed"
[ "$failed" -eq 0 ] || failures=$((failures + 1))

[ "$failures" -eq 0 ] && echo "ALL PASSED" || echo "FAILED ($failures suite(s))"
[ "$failures" -eq 0 ]
