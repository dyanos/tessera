import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

compiler = Path(sys.argv[1]).resolve()
tests = Path(__file__).resolve().parent
source = tests / "positive/11_tensor/133_view_reduction.csec"

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    objects = []
    for mode in ("auto", "material", "fused"):
        ir = work / (mode + ".ll")
        subprocess.run([compiler, "--emit-ir", source, "-o", ir], check=True,
                       env=dict(os.environ, TESS_VIEW_PLAN=mode))
        subprocess.run([compiler, "--run-ir", ir], check=True)
        text = ir.read_text()
        assert "tensor.view.outside" in text
        for name in ("sum", "dot"):
            kernel = re.search(r"define internal double @view\." + name + r"\(.*?\n}", text, re.S)[0]
            assert "tensor.check" not in kernel and "icmp ult" in kernel
            if name == "sum":
                assert "malloc" not in kernel
        kernel = re.sub(r" #\d+ \{", " {", kernel)
        kernel = kernel.replace("internal double @view.dot", "double @dot_" + mode)
        kernel = kernel.replace("@malloc(", "@track(")
        ir.write_text("declare ptr @track(i64)\ndeclare void @free(ptr)\n" + kernel)
        obj = mode + ".obj"
        start = time.perf_counter()
        subprocess.run(["llc", "-filetype=obj", "-O2", ir, "-o", obj], cwd=tmp, check=True)
        print(f"{mode} llc_ms {(time.perf_counter() - start) * 1000:.3f}", flush=True)
        objects.append(obj)
    subprocess.run(["cl", "/nologo", "/O2", tests / "view_cost.c", *objects], cwd=tmp, check=True)
    subprocess.run([work / "view_cost.exe"], check=True)

