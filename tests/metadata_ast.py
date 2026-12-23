"""Run from an MSVC developer shell with a Ninja build using CMAKE_EXPORT_COMPILE_COMMANDS."""
import json
import os
import subprocess
import sys
from pathlib import Path

build = Path(sys.argv[1]).resolve()
compiler = Path(os.environ["TESS"]).resolve(strict=True)
source = Path(__file__).with_suffix(".cpp").resolve()
commands = json.loads((build / "compile_commands.json").read_text())
driver = next(c for c in commands if c["file"].endswith("/src/main.cpp"))
flags = driver["command"].split(" /Fo")[0]
subprocess.run(flags + f' /Fometadata_ast.obj /c "{source}"', cwd=build, check=True)
objects = [f'"{c["output"]}"' for c in commands
           if "/tess.dir/" in c["output"] and c != driver]
libs = next(line.split(" = ", 1)[1] for line in (build / "build.ninja").read_text().splitlines()
            if line.startswith("  LINK_LIBRARIES = ") and "LLVM" in line)
(build / "metadata_ast.rsp").write_text(" ".join(objects) + "\n" + libs)
exe = build / "metadata_ast.exe"
subprocess.run(["link", "/nologo", "/LTCG", "/OUT:" + str(exe), "metadata_ast.obj",
                "@metadata_ast.rsp"], check=True, cwd=build)
env = dict(os.environ, PATH=str(compiler.parent) + os.pathsep + os.environ["PATH"])
sys.exit(subprocess.run([exe], env=env, timeout=60).returncode)
