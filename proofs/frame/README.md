# Frame verification

Build the native compiler with Z3 and put Lean 4.19.0 on PATH. From the repository root in PowerShell, set TESS to the compiler's absolute path and run

```powershell
Push-Location proofs/frame
lake build
if ($LASTEXITCODE) { throw "lake build failed" }
Pop-Location
$checker = (Resolve-Path proofs/frame/.lake/build/bin/framecheck.exe).Path
& $env:TESS --verify --verify-frame --frame-extended --frame-checker $checker tests/verify/05_mut_and_wellformed.csec
```

Fixture 05 intentionally exits 1. Its five remaining errors are on lines 15, 36, 46, 57 and 59. Without the extension the loop assertion on line 31 also fails. Plain verification additionally fails on line 18.

## Modes

- `--audit-frame` emits diagnostics without changing symbolic states. `--verify-frame` uses the native summaries. Both require verification mode.
- `--frame-extended` refines loop writes per borrow. Within this option every Int-returning function with a mutable parameter uses the status convention. Zero means success, every other value means recoverable error. The verifier checks parameter preservation on both return paths. Unsupported exits are inconclusive. Termination is a separate obligation.
- Field support covers straight-line, parameterless callers with fresh, flat records initialized by Int literals, direct single-argument mutable calls, and equality assertions on individual fields. The callee may assign literals to fields on the parameter or fresh records. Unknown aliases invalidate all fields. Unsupported object paths, overlapping indices and nested mutations receive no preservation assumption.
- `--frame-ir FILE` exports scalar F1 obligations to a new file. Check diagnostics and exit status separately. An assertion failure can coexist with valid frame summaries.
- `--frame-checker PATH` requires a trusted executable and verifies its exit status and complete response before Z3 consumes any summary. An empty scalar set, field evidence, a mismatch or a checker failure blocks this mode. The native-only modes remain available without Lean.

## F1 and trust boundary

Each row contains `F1 declaration formal count verdict source | candidate`. Declaration numbers follow top-level function order. Locations start with zero-based parameter indices and continue with local declarations. Count measures source tokens. Both streams are postfix programs. Tokens are `s` for skip, `w:k` for a store, `u` for unsupported effects, `;` for sequencing, `b` for a nondeterministic branch and `c:d:f:a` for a call with declaration d, formal f and actual a. The preceding call body is inlined. Cycles are unsupported. Each row is limited to 4096 source tokens and the exporter limits nesting to 256.

The exporter enumerates AST children directly and via the generic walker. Both traversals share typed bindings and lowering rules. Lean compares the programs, checks structure and recomputes the verdict. Frame.sound covers terminating executions of this scalar model. It assumes faithful extraction, binding and serialization. It does not establish the correctness of the compiler, parser, Z3 encoding, field analysis or LLVM lowering.

Batch.complete covers a finite single-threaded batch given terminating callbacks that preserve the pending input, cursor and accumulated logs. The loop records attempts and appends results. Callback context can change, so later result values can depend on prior failures. Process termination, external I/O failures and concurrent mutation are outside the theorem.

Run `python tests/lean_frame.py -v`, `python tests/lean_frame_native.py -v`, `python tests/batch_isolation.py -v` and `python -m unittest discover -s tests -p 'test_frame*.py' -v` from the root. The batch example runs with `& $env:TESS --run tests/frame_batch/batch.t -- A ok B err C ok`. See the [rule registry](../../scripts/frame_rules/README.md) for independent evaluation and rollback.
