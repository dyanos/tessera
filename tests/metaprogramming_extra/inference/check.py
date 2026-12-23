import json
from pathlib import Path
import sys
import tempfile

sys.dont_write_bytecode = True
here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parents[1] / "metaprogramming"))
import run

compiler = Path(sys.argv[1]).resolve()
base = run.reference("851ee0f2b309b5adbd4933575735568870a091fc")
run.verify(base)
original = run.HERE
run.HERE = here
if sys.argv[2] == "--review":
    import subprocess
    run.check(not subprocess.check_output(["git", "ls-tree", "HEAD", "--", here.relative_to(run.ROOT)], cwd=run.ROOT), "already frozen")
    files = run.snapshot()
else:
    files = run.reference(sys.argv[2])
logs = Path(tempfile.mkdtemp(prefix="tess-inference-"))
print(logs)
results = {}
for n in range(1, 9):
    key = f"I{n:02d}"
    case = dict(id=key, source=key+".t", out="7\n")
    if n <= 3:
        case.update(error="TM_INFERENCE_CYCLE", line=4, col=18)
    folder = logs / key
    folder.mkdir()
    run.verify(files)
    try:
        actual = run.run(case, folder, compiler, False)
        results[key] = dict(passed=True, expected=case, actual=actual)
    except Exception as error:
        results[key] = dict(passed=False, expected=case, actual=str(error))
    finally:
        run.verify(files)
    print(key, "PASS" if results[key]["passed"] else results[key]["actual"][:320])
    run.write(logs / "results.json", results)
run.HERE = original
run.verify(base)
sys.exit(0 if len(results) == 8 and all(r["passed"] for r in results.values()) else 1)
