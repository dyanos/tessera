import argparse
import collections
import json
import os
from pathlib import Path
import re
import shutil
import signal
import statistics
import struct
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
PROBE = Path(__file__).with_name("absolute_memory_probe.cpp")
REGIONS = [
    dict(file="device.csec", name="Buffer", kind="ram", base="0x20000000", bytes="256", type="ui32", mode="rw"),
    dict(file="device.csec", name="Status", kind="mmio", base="0x40001000", bytes="4", type="ui32", mode="ro"),
    dict(file="device.csec", name="Tx", kind="mmio", base="0x40001004", bytes="4", type="ui32", mode="wo"),
]


def prelude(regions):
    return "import std.memory;\n" + "".join(
        "unsafe region {name} = std.memory.{kind}({base}, {bytes}, {type}, {mode});\n".format(**r)
        for r in regions
    )


PROGRAM = prelude(REGIONS) + """
external def memoryProbe(): Int;
external def nextWord(): ui32;
external def nextAddress(): ui64;
def constantRead(unused: ui64): ui32 {
    unsafe access(Buffer) { return Buffer.readVolatile(0x20000000); }
}
def dynamicRead(addr: ui64): ui32 {
    unsafe access(Buffer) { return Buffer.readVolatile(addr); }
}
def pointerPair(addr: ui64): ui32 {
    unsafe access(Buffer) {
        val p = Buffer.ptr(addr);
        val a = p.readVolatile();
        val b = p.readVolatile();
        return a + b;
    }
}
def roundTrip(addr: ui64, value: ui32): ui32 {
    unsafe access(Buffer) {
        val p = Buffer.ptr(addr);
        p.write(value);
        return p.read();
    }
}
def writeOnce(addr: ui64) {
    unsafe access(Buffer) { Buffer.write(addr, nextWord()); }
}
def readOnce(): ui32 {
    unsafe access(Buffer) { return Buffer.readVolatile(nextAddress()); }
}
def writeLoop(start: ui64, count: Int) {
    unsafe access(Buffer) {
        if (count < 0) { return; }
        var i: Int = 0;
        var addr: ui64 = start;
        while (i < count) {
            Buffer.writeVolatile(addr, nextWord());
            addr += 4;
            i += 1;
        }
    }
}
def readStatus(): ui32 {
    unsafe access(Status) {
        val a = Status.read(0x40001000);
        val p = Status.ptr(0x40001000);
        return a + p.read();
    }
}
def sendTwice(value: ui32) {
    unsafe access(Tx) {
        val p = Tx.ptr(0x40001004);
        p.write(value);
        Tx.write(0x40001004, value);
    }
}
def main(): Int { return memoryProbe(); }
"""


def run(command, cwd=ROOT, **env):
    return subprocess.run(command, cwd=cwd, env={**os.environ, **env}, capture_output=True,
                          text=True, errors="replace", timeout=60)


def require(ok, msg):
    if not ok:
        raise AssertionError(msg)


def success(result):
    require(result.returncode == 0, result)
    return result.stdout


def function(ir, name):
    match = re.search(r"^define [^\n]*@_" + name + r"\([^\n]*\{(.*?)^\}", ir, re.M | re.S)
    require(match, f"missing function {name}")
    return match[1]


def check_ir(ir, optimized):
    for name, op, count in [("constantRead", "load", 1), ("readStatus", "load", 2),
                            ("sendTwice", "store", 2), ("pointerPair", "load", 2)]:
        body = function(ir, name)
        require(re.findall(r"(load|store) volatile i32\b", body) == [op] * count, body)
        require(not re.search(r"\b(atomic|fence|cmpxchg|atomicrmw)\b", body), body)
        if name == "pointerPair":
            require(body.count("@llvm.trap(") == 1, body)
        else:
            require(not re.search(r"\bbr i1|@llvm.trap", body), body)
            if optimized:
                require(not re.search(r"\bcall\b", body), body)
    require("volatile" not in function(ir, "roundTrip"), "RAM defaulted to volatile")


def check_assembly(tool, obj, triple):
    asm = success(run([tool, "-d", "--no-show-raw-insn", obj]))
    for name, count in [("constantRead", 1), ("readStatus", 2), ("sendTwice", 2)]:
        block = re.search(r"<_+" + name + r">:\n(.*?)(?:\n\n|\Z)", asm, re.S)
        require(block, f"missing assembly for {name}")
        body = block[1]
        require(not re.search(r"\b(callq?|bl|j\w+|mfence|lfence|sfence|dmb|dsb)\b", body), body)
        if triple.startswith("x86_64"):
            require(len(re.findall(r"\b(?:movl|addl)\b[^\n]*0x(?:4000100[04]|20000000)", body)) == count, body)
        elif triple.startswith("aarch64"):
            require(len(re.findall(r"\b(?:ldr|str)\s+w\d+", body)) == count, body)


def probe_runtime(work, exe, benchmark):
    page = work / "page.bin"
    for mode in ["valid", "loop", "align", "below", "above", "wide"]:
        page.write_bytes(bytes(4096))
        result = run([exe], cwd=work, TESS_MEMORY_TEST=mode)
        if mode == "valid":
            success(result)
            continue
        if os.name == "nt":
            require(result.returncode & 0xffffffff in (0xC000001D, 0x80000003), result)
        else:
            require(result.returncode in (-signal.SIGILL, -signal.SIGTRAP), result)
        expected = [0] * 1024
        if mode == "loop":
            expected[1] = 2
            expected[62:64] = [42, 42]
        require(page.read_bytes() == struct.pack("=1024I", *expected), f"incorrect effects before trap in {mode}")
    if benchmark:
        values = collections.defaultdict(list)
        for line in success(run([exe], cwd=work, TESS_MEMORY_TEST="bench")).splitlines():
            name, ns = line.split()
            values[name].append(float(ns))
        for name, times in values.items():
            print(f"{name}: {statistics.median(times):.3f} ns/load median, {statistics.stdev(times):.3f} sd")


def test_compiler(compiler, work, probe, clang, objdump, selfhost, benchmark):
    src = work / "device.csec"
    out = work / "device.ll"
    policy = work / "map.json"
    other = work / "other.csec"
    other.write_text("import std.memory;\n", encoding="utf-8")
    src.write_text("def main(): Int = 0;\n", encoding="utf-8")
    success(run([compiler, "--emit-ir", src, "-o", out]))
    triple = re.search(r'target triple = "([^"]+)"', out.read_text(encoding="utf-8"))[1]
    grant = dict(version=1, target=triple, regions=REGIONS)
    print(f"Testing {compiler.name} on {triple}", flush=True)

    def compile_source(source, config=grant, opt="-O0", reject=False):
        src.write_text(source, encoding="utf-8")
        out.unlink(missing_ok=True)
        args = [compiler, src, out, "llvm"] if selfhost else [compiler, "--emit-ir", src, "-o", out]
        if config is not None:
            policy.write_text(config if isinstance(config, str) else json.dumps(config), encoding="utf-8")
            args.extend(["--memory-map", policy])
        result = run([*args, opt])
        if reject:
            require(0 < result.returncode < 128 and not out.exists(), (source, config, result))
            require(result.stderr or result.stdout, "missing diagnostic")
        else:
            success(result)
            return out.read_text(encoding="utf-8")

    for opt in ("-O0", "-O2"):
        check_ir(compile_source(PROGRAM, opt=opt), opt == "-O2")
        obj = work / "device.obj"
        exe = work / "probe.exe"
        success(run([compiler, "--emit-obj", src, "-o", obj, "--memory-map", policy, opt]))
        if opt == "-O2" and objdump:
            check_assembly(objdump, obj, triple)
        success(run([clang, obj, probe, "-o", exe]))
        probe_runtime(work, exe, benchmark and opt == "-O2")

    prefix = prelude(REGIONS)
    read = "def readIt(addr: ui64): ui32 { unsafe access(Buffer) { return Buffer.read(addr); } }\n"
    main = "def main(): Int = 0;\n"
    program = prefix + read + main
    src.write_text(program, encoding="utf-8")
    for mode in ("--verify", "--run"):
        result = run([compiler, mode, src, "--memory-map", policy])
        require(0 < result.returncode < 128, result)
    if selfhost:
        out.unlink(missing_ok=True)
        result = run([compiler, src, out, "c"])
        require(0 < result.returncode < 128 and not out.exists(), result)
    compile_source(program.replace("256, ui32, rw", "256, ui32, ro"))
    compile_source(program.replace("Buffer.read(addr)", "Buffer.read(0x200000FC)"))
    compile_source(program.replace("addr: ui64", "addr: ui32"))
    compile_source(program.replace(
        "return Buffer.read(addr);", "Buffer.write(addr, 42); return Buffer.read(addr);"))
    other.write_text(prefix + read, encoding="utf-8")
    imported = 'import "other.csec";\n'
    imported_map = dict(grant, regions=[dict(r, file=other.name) for r in REGIONS])
    compile_source(imported + main, imported_map)
    compile_source(imported + read.replace("readIt", "notLocal") + main, imported_map, reject=True)
    other.write_text("import std.memory;\n", encoding="utf-8")
    compile_source(program.replace("import std.memory;", "/*\nimport std.memory;\n*/"), reject=True)
    compile_source(program.replace("import std.memory;", "import std.memory = m;"), reject=True)
    compile_source(program.replace("import std.memory;", "import std.memory;\n" + prefix.splitlines()[1]), reject=True)
    fake = work / "std" / "memory.csec"
    fake.parent.mkdir(exist_ok=True)
    fake.write_text("def ram(): Int = 0;\n", encoding="utf-8")
    compile_source(program, reject=True)
    fake.unlink()
    widths = (8, 16, 32, 64) if struct.calcsize("P") == 8 else (8, 16, 32)
    registers = [dict(REGIONS[1], name=f"Port{w}", type=f"ui{w}", base=hex(0x40001000 + w),
                      bytes=str(w // 8), mode="rw") for w in widths]
    ports = prelude(registers) + "".join(
        "def echo{name}(addr: ui32, value: {type}): {type} {{ unsafe access({name}) {{ "
        "{name}.write(addr, value); return {name}.read(addr); }} }}\n".format(**r) for r in registers)
    ir = compile_source(ports + main, dict(grant, regions=registers), opt="-O2")
    for w in widths:
        body = function(ir, f"echoPort{w}")
        require(re.findall(r"(load|store) volatile i(\d+)", body) == [("store", str(w)), ("load", str(w))], body)
    maximum = (1 << (8 * struct.calcsize("P"))) - 1
    top = [dict(REGIONS[0], base=hex(maximum - 3), bytes="4")]
    compile_source(prelude(top) + read.replace("Buffer.read(addr)", f"Buffer.read({hex(maximum - 3)})") + main,
                   dict(grant, regions=top))
    cases = [
        None, dict(grant, version=2), dict(grant, target="wrong"), dict(grant, regions=[]),
        dict(grant, unexpected=True), dict(grant, regions=REGIONS + REGIONS[:1]),
        dict(grant, regions=REGIONS + [dict(REGIONS[0], name="Alias", base="0x20000004")]),
        json.dumps(grant).replace('"version": 1', '"version": 1, "version": 1'),
    ]
    for diff in (dict(file=other.name), dict(mode="ro"), dict(kind="mmio"), dict(type="ui8"),
                 dict(bytes="255"), dict(base="0"), dict(base=hex(maximum - 3)), dict(base="0x20000001")):
        cases.append(dict(grant, regions=[dict(REGIONS[0], **diff), *REGIONS[1:]]))
    for config in cases:
        compile_source(program, config, reject=True)

    indirect = "def wrap(addr: ui64): ui32 = readIt(addr);\nconstexpr def evaluate(a: ui64): ui32 = wrap(a);\n"
    compile_source(prefix + read + indirect + main, reject=True)
    macro = "import std.memory;\nmacro makeRegion { () => { " + prefix.splitlines()[1] + " }; }\nmakeRegion!();\n"
    compile_source(macro + main, reject=True)
    compile_source(prefix + "def bad(x: ui64) { unsafe access(Buffer) { Buffer.write(0x20000000, x); } }\n"
                   + main, reject=True)
    for before, after in [
        ("import std.memory;", ""), ("import std.memory;", 'import "other.csec";'),
        ("std.memory.ram", "ram"), ("std.memory.ram", "local.ram"),
        ("unsafe access(Buffer)", "unsafe"), ("unsafe access(Buffer)", "unsafe access(Tx)"),
        ("unsafe access(Buffer)", "unsafe access(Unknown)"), ("addr: ui64", "addr: Long"),
        ("def readIt", "constexpr def readIt"), ("Buffer.read(addr)", "Tx.read(0x40001004)"),
        ("addr: ui64", "addr: ui64, Buffer: ui64"),
    ]:
        compile_source(program.replace(before, after), reject=True)
    for address in ["0", "0x1FFFFFFC", "0x20000100", "0x200000FE", "0x20000001", "0x10000000000000000"]:
        compile_source(program.replace("Buffer.read(addr)", f"Buffer.read({address})"), reject=True)
    for statement in [
        "unsafe access(Status) { Status.write(0x40001000, value); }",
        "unsafe access(Tx) { val x = Tx.read(0x40001004); }",
        "unsafe access(Status) { val p = Status.ptr(0x40001000); p.write(value); }",
        "unsafe access(Tx) { val p = Tx.ptr(0x40001004); val x = p.read(); }",
        "unsafe access(Buffer) { unsafe access(Status) { val x = Status.read(0x40001000); } }",
        "unsafe access(Buffer) { var p = Buffer.ptr(addr); }",
        "unsafe access(Buffer) { Buffer.write(addr, 4294967296); }",
        "unsafe access(Buffer) { val Buffer = 1; }",
        "unsafe access(Buffer) { val p = Buffer.ptr(addr); } val x = p.read();",
    ]:
        compile_source(prefix + "def bad(addr: ui64, value: ui32) { " + statement + " }\n" + main, reject=True)
    for action in ["return p;", "val q = p;", "val x = *p;", "val x = &p;", "val x = p + 1;",
                   "consume(p);", "val f = () -> p.read();", "val q: unsafe *ui32 = p;"]:
        bad = "external def consume(x: unsafe *ui32);\ndef bad(addr: ui64): ui32 { unsafe access(Buffer) { "
        compile_source(prefix + bad + "val p = Buffer.ptr(addr); " + action + " return 0; } }\n" + main,
                       reject=True)
    print(f"{compiler.name}: passed")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--selfhost", type=Path)
    parser.add_argument("--clang", default=shutil.which("clang++") or r"C:\Program Files\LLVM\bin\clang++.exe")
    parser.add_argument("--objdump")
    parser.add_argument("--benchmark", action="store_true")
    args = parser.parse_args()
    objdump = args.objdump or shutil.which("llvm-objdump", path=str(Path(args.clang).parent)) or shutil.which("llvm-objdump")
    if not objdump:
        print("No llvm-objdump available, skipping machine code inspection.")
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        probe = work / "probe.obj"
        success(run([args.clang, "-std=c++17", "-O2", "-c", PROBE, "-o", probe]))
        for compiler in (args.compiler, args.selfhost):
            if compiler:
                test_compiler(compiler.resolve(), work, probe, args.clang, objdump, compiler == args.selfhost,
                              args.benchmark)


if __name__ == "__main__":
    main()
