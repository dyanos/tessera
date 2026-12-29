import argparse
import json
import re
import sys
import xml.etree.ElementTree as ET
from collections import Counter, defaultdict
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
NATIVE = SRC / "NativeRuntime.cpp"
MODULES = SRC / "native_runtime"
SCRIPT = {SRC / f"script_{name}.cpp" for name in ("engine", "worker", "transport", "transport_linux")}
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+\.inc)"', re.M)
GUARD = re.compile(r'^#ifndef\s+(CSEC_SEPARATE_\w+)\s+#include\s+"([^"]+\.inc)"\s+#endif', re.M)


def compare(label, expected, actual):
    counts = Counter(actual)
    for path in sorted(expected | counts.keys()):
        if counts[path] != int(path in expected):
            yield f"{label}: {path.relative_to(ROOT)} expected {int(path in expected)}, found {counts[path]}"


def modules(source, active=()):
    if source in active:
        raise ValueError(f"Runtime include cycle at {source}")
    for name in INCLUDE.findall(source.read_text(encoding="utf-8-sig")):
        child = (source.parent / name).resolve()
        yield child
        if child.is_file():
            yield from modules(child, (*active, source))


def check_runtime(guards, wrappers):
    yield from compare("single-file runtime", set(MODULES.rglob("*.inc")), modules(NATIVE))
    separate = set()
    for _, name in guards:
        source = NATIVE.parent / name
        separate.add(source)
        separate.update(modules(source))
    included = (module for source in wrappers for module in modules(source))
    yield from compare("separate runtime units", separate, included)
    batch = (ROOT / "build_runtime.bat").read_text(encoding="utf-8-sig").lower().replace("\\", "/")
    if "cmake --build" not in batch:
        for name in ("src/nativeruntime.cpp", "csec_native_runtime_build", "winhttp.lib"):
            if name not in batch:
                yield f"build_runtime.bat: missing {name}"
        if any(flag.lower() in batch for flag, _ in guards):
            yield "build_runtime.bat: single-file build cannot omit separate runtime units"
    output = (SRC / "compiler_output.cpp").read_text(encoding="utf-8-sig")
    for option in ("/DCSEC_NATIVE_STATIC", "-DCSEC_NATIVE_STATIC"):
        if option not in output:
            yield f"static runtime: missing {option}"


def check_cmake(database, core, guards, wrappers):
    targets = defaultdict(list)
    flags = {}
    for item in json.loads(database.read_text(encoding="utf-8-sig")):
        source = (Path(item["directory"]) / item["file"]).resolve()
        if SRC not in source.parents or source.suffix != ".cpp":
            continue
        command = item.get("command") or " ".join(item["arguments"])
        target = re.search(r"CMakeFiles/([^/]+)\.dir/", (item.get("output") or command).replace("\\", "/"))
        if not target:
            yield f"unknown CMake target for {source}"
            continue
        targets[target[1]].append(source)
        flags[source] = command
    drivers = {"tess": SRC / "cli.cpp", "tess_compiler": SRC / "compiler_driver.cpp"}
    for name, source in drivers.items():
        yield from compare(name, {source}, targets[name])
    yield from compare("tess_passes", core - set(drivers.values()) - {NATIVE}, targets["tess_passes"])
    runtime = {NATIVE, *wrappers}
    yield from compare("csec_native_runtime", runtime, targets["csec_native_runtime"])
    for source in runtime:
        if "CSEC_NATIVE_RUNTIME_BUILD" not in flags.get(source, ""):
            yield f"{source.name}: missing CSEC_NATIVE_RUNTIME_BUILD"
    for flag, _ in guards:
        if flag not in flags.get(NATIVE, ""):
            yield f"NativeRuntime.cpp: missing {flag} in CMake build"
    extra = SCRIPT - {SRC / "script_transport.cpp", SRC / "script_transport_linux.cpp"}
    if sys.platform == "darwin":
        extra.update((SRC / "macos").glob("*.cpp"))
    else:
        extra.add(SRC / ("script_transport.cpp" if sys.platform == "win32" else "script_transport_linux.cpp"))
    for path in sorted(extra - {p for files in targets.values() for p in files}):
        yield f"CMake: missing {path.relative_to(ROOT)}"


def main():
    parser = argparse.ArgumentParser(description="Compare compiler and runtime source lists.")
    parser.add_argument("--compile-commands", type=Path, help="CMake compile_commands.json for the host platform")
    args = parser.parse_args()
    wrappers = set(MODULES.rglob("*.cpp"))
    guards = GUARD.findall(NATIVE.read_text(encoding="utf-8-sig"))
    core = set(SRC.rglob("*.cpp")) - SCRIPT - wrappers - set((SRC / "macos").rglob("*.cpp"))
    project = ET.parse(ROOT / "csec++.vcxproj")
    visual_studio = [path for item in project.findall(".//{*}ClCompile[@Include]")
                     for path in ROOT.glob(item.get("Include").replace("\\", "/"))]
    sources = set(SRC.rglob("*.cpp")) | {ROOT / "selfhost/compiler_bridge.cpp"}
    errors = list(compare("csec++.vcxproj", sources, visual_studio))
    build = project.findtext(".//{*}TesseraBuild", "")
    if "cmake --build" not in build or "--target tess-selfhost-stage2" not in build:
        errors.append("csec++.vcxproj: use the CMake stage2 target")
    errors.extend(check_runtime(guards, wrappers))
    if args.compile_commands:
        errors.extend(check_cmake(args.compile_commands, core, guards, wrappers))
    else:
        print("CMake targets not checked. Pass --compile-commands from CMAKE_EXPORT_COMPILE_COMMANDS=ON.")
    if errors:
        raise SystemExit("\n".join(errors))
    print(f"Build sources checked: {len(core)} compiler sources, {len(list(modules(NATIVE)))} runtime modules")


if __name__ == "__main__":
    main()
