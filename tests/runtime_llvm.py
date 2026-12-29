import argparse
import ctypes as ct
import os
import subprocess
import tempfile
from pathlib import Path


RETURN_TYPES = {
    "Boolean": ("i1", "true"),
    "Byte": ("i8", "2"),
    "Short": ("i16", "3"),
    "Int": ("i32", "4"),
    "Long": ("i64", "5"),
    "Float": ("float", "0.5"),
    "Double": ("double", "1.5"),
    "String": ("ptr", '"text"'),
}


def cases():
    yield "call", "def add(x: Int): Int = x + 1\ndef main(): Int = add(21)", 22
    yield "helper", ("def kindIdentifier(): Char = 'I'\n"
                     "def main(): Int { if (kindIdentifier() == 'I') { return 22; } return 3; }"), 22
    yield "literal", ('def greeting(): String = "hello"\n'
                      'def main(): Int { val text = greeting(); return text.length; }'), 5
    yield "object", "object State { val x: Int = 1; def read(): Int = x }\ndef main(): Int = State.read()", 1
    yield "object shadow", ("object State { val x: Int = 1; def get(x: Int): Int = x }\n"
                            "def main(): Int = State.get(22)"), 22
    yield "field", ("class Foo(val x: Int) { def value(): Int = x }\n"
                    "def main(): Int { val f = new Foo(22); return f.value(); }"), 22
    yield "method", ("class Foo(val x: Int) { def add(x: Int): Int = x + 1 }\n"
                     "def main(): Int { val f = new Foo(30); return f.add(21); }"), 22
    yield "scalar receiver", ("class Holder(x: Int) { def get(x: Int): Int = x }\n"
                              "def main(): Int { val f = new Holder(30); return f.get(22); }"), 22
    for param in ("x: Int", "val x: Int"):
        for body in ("= this.x + x", "{ return this.x + x; }", "= this.get() + x"):
            yield "receiver", (f"class Counter({param}) {{ def get(): Int = x def probe(x: Int): Int {body} }}\n"
                               "def main(): Int { val c = new Counter(7); return c.probe(3); }"), 10
    yield "parent", ("class Base(x: Int) { def get(): Int = this.x }\n"
                     "class Counter(x: Int) extends Base { def probe(x: Int): Int = super.get() + x }\n"
                     "def main(): Int { val c = new Counter(7); return c.probe(3); }"), 10
    yield "field write", ("class Counter(var x: Int) { def probe(x: Int): Int { this.x = x + 4; return this.x + x; } }\n"
                          "def main(): Int { val c = new Counter(1); return c.probe(3); }"), 10
    yield "local", ("class Foo(val x: Int) { def get(): Int { val x = 9; return x; } }\n"
                    "def main(): Int { val f = new Foo(30); return f.get(); }"), 9
    yield "parameter", ("class Foo(val x: Int) { def get(): Int = x }\n"
                        "def other(x: Int): Int = x\ndef main(): Int = other(22)"), 22
    yield "branch", ("def choose(x: Int): Int { if (x == 0) { return 1; } }\n"
                     "def main(): Int = choose(2)"), 0
    yield "lambda", "def main(): Int { val f = [=](a: Int) -> { if (a > 0) { return a; } }; return f(8); }", 8
    yield "capture", "def main(): Int { val x = 5; val f = [=](n: Int) -> { return n + x; }; return f(6); }", 11
    yield "array", "def main(): Int { val xs = [1, 2]; return xs[0]; }", 1
    yield "dictionary", "def main(): Int { val xs = {1: 2}; return xs[1]; }", 2
    for body in ("= f(2)", "{ return f(2); }"):
        apply = f"def apply(f: (Int) => Int): Int {body}\n"
        yield "named", apply + "def inc(x: Int): Int = x + 20\ndef main(): Int = apply(inc)", 22
        yield "shadow", ("def f(x: Int): Int = x + 1\n" + apply +
                         "def main(): Int { val g = [=](x: Int) -> { return x + 20; }; return apply(g); }"), 22
    for name, (_, value) in RETURN_TYPES.items():
        condition = "test()" if name == "Boolean" else f"test() == {value}"
        main = f"def main(): Int {{ if ({condition}) {{ return 22; }} return 3; }}"
        expected, empty = 22, 3
        if name == "String":
            main = "def main(): Int { val result = test(); return result.length; }"
            expected, empty = 4, 0
        for body in ("= " + value, "{ return " + value + "; }", "{}"):
            yield name, f"def test(): {name} {body}\n{main}", empty if body == "{}" else expected


def check(library, compiler):
    def bind(name, result, *arguments):
        function = getattr(library, "csec_" + name)
        function.argtypes = arguments
        function.restype = result
        return function

    handle = ct.c_longlong
    pointer = ct.c_void_p
    helper = bind("llvm_lexer_helper_definition", pointer, ct.c_char_p)
    tokenize = bind("tokenize_source", pointer, ct.c_char_p)
    release = bind("token_buffer_release", None, pointer)
    new_builder = bind("string_builder_new", handle)
    finish = bind("string_builder_finish", pointer, handle)
    generate = bind("generate_llvm_module_into", ct.c_int, pointer, handle)
    generate_function = bind("generate_llvm_function_definition", pointer, pointer, ct.c_int)
    return_type = bind("function_return_type_at", pointer, pointer, ct.c_int)
    free = bind("free", None, pointer)

    def take(text):
        if not text:
            raise RuntimeError("Missing result buffer")
        try:
            return ct.string_at(text)
        finally:
            free(text)

    for name in (b"kindIdentifier", b"generateIRAssignment", b"llvmCallArgumentValue", b"llvmBlockEndsWithTopLevelReturn"):
        if b"@" + name + b"(" not in take(helper(name)):
            raise RuntimeError(f"Incorrect LLVM helper for {name!r}")
    if take(helper(b"unknown")):
        raise RuntimeError("Unexpected definition for an unknown helper")

    for source, expected in ((b"def answer(): Int = 22", b"Int"), (b"def answer() {}", b"Unit")):
        tokens = tokenize(source)
        try:
            if take(return_type(tokens, 0)) != expected or b"@answer(" not in take(generate_function(tokens, 0)):
                raise RuntimeError(f"Incorrect signature for {source!r}")
        finally:
            release(tokens)

    env = os.environ.copy()
    env.pop("CSEC_LEAK_CHECK", None)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "module.ll"
        for index, (name, source, expected) in enumerate(cases(), 1):
            tokens = tokenize(source.encode())
            builder = new_builder()
            try:
                status = generate(tokens, builder)
                ir = take(finish(builder))
            finally:
                release(tokens)
            if status or b"define i32 @main(" not in ir:
                raise RuntimeError(f"Failed to emit {index} ({name})")
            if name in RETURN_TYPES:
                signature = f"define {RETURN_TYPES[name][0]} @test()".encode()
                if signature not in ir:
                    raise RuntimeError(f"Missing {signature!r} in module {index}")
            if compiler:
                path.write_bytes(ir)
                run = subprocess.run([compiler, "--run-ir", path], cwd=folder, env=env, timeout=30,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                if run.returncode != expected or run.stderr:
                    raise RuntimeError(f"Module {index} ({name}) returned {run.returncode}, "
                                       f"expected {expected}: {run.stderr!r}")
        print(f"Self-host LLVM modules {'executed' if compiler else 'generated'}: {index}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("library", type=Path)
    parser.add_argument("--compiler", type=Path)
    args = parser.parse_args()
    check(ct.CDLL(str(args.library.resolve(strict=True))), args.compiler.resolve(strict=True) if args.compiler else None)
