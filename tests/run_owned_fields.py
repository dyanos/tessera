import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def cases():
    yield "array element", "", "val xs = new Int[2]; xs[1] = 8; return xs[1] - 8;", ""
    yield "val rebind", "", "val xs = new Int[2]; xs = new Int[3]; return 0;", "immutable|read-only|val"
    yield "value copy", "struct Point(var x: Int) {}", (
        "val a = new Point(1); val b = a; b.x = 2; return a.x * 10 + b.x - 12;"
    ), ""
    source = "val items = new Int[2]; items[0] = 7; "
    move = source + "val u = new User(<- items); "
    for kind in ("class", "struct"):
        user = f"{kind} User(var inventory: Array[Int]) {{}}"
        yield kind + " explicit move", user, move + (
            "if (u.inventory[0] != 7) { return 1; } "
            "u.inventory = new Int[4]; u.inventory[3] = 8; return u.inventory[3] - 8;"
        ), ""
        yield kind + " implicit transfer", user, source + "val u = new User(items); return 0;", "ownership|move|<-"
        yield kind + " use after move", user, move + "return items[0];", "moved"
        yield kind + " self assignment", user, move + "u.inventory = u.inventory; return 0;", "field|ownership|move"
        yield kind + " field alias", user, move + (
            "val v = new User(new Int[2]); v.inventory = u.inventory; return 0;"
        ), "field|ownership|move"
        yield kind + " val contents", user.replace("var inventory", "val inventory"), move + (
            "u.inventory[0] = 9; return u.inventory[0] - 9;"
        ), ""
    user = "struct User(var inventory: Array[Int]) {}"
    yield "move struct", user, move + "val next = <- u; return next.inventory[0] - 7;", ""
    yield "copy owning struct", user, move + "val other = u; return 0;", "ownership|move|<-|owned"
    yield "nested owner", user + "\nstruct Group(user: User) {}", move + (
        "val group = new Group(<- u); return 0;"
    ), ""
    for name, declaration, ty, value in [
        ("class", "class Item(id: Int) {}", "Item", "new Item(7)"),
        ("dict", "", "Dict<String, Int>", '{"one": 1}'),
        ("set", "", "Set<Int>", "{1, 2}"),
    ]:
        holder = declaration + f"\nstruct Bag(var data: {ty}) {{}}"
        source = f"val data: {ty} = {value}; "
        yield name + " owner", holder, source + f"val bag = new Bag(<- data); bag.data = {value}; return 0;", ""
        yield name + " alias", holder, source + "val bag = new Bag(data); return 0;", "ownership|move|<-"

    user += " "
    yield from [
        ('function', user + 'def consume(u: User): Int { return u.inventory[0]; }',
         move + 'return consume(<- u) - 7;', ''),
        ('factory', user + 'def make(): User { ' + move + 'return u; }',
         'val u = make(); return u.inventory[0] - 7;', ''),
        ('factoryNew', user + 'def make(): User {return new User(new Int[2]); }',
         'val u = make(); u.inventory[0] = 1; return u.inventory[0] - 1;', ''),
        ('moveoverwrite', user,
         move + 'var v = new User(new Int[3]); v = <- u; return v.inventory[0] - 7;', ''),
        ('body', 'struct S { var xs: Array[Int] = new Int[2]; }',
         'val s = new S(); s.xs[0]=8; return s.xs[0] - 8;', ''),
        ('nestedClass', user + 'class C(u: User) {}',
         move + 'val c = new C(<- u); return 0;', ''),
        ('selfMove', user,
         'var u = new User(new Int[2]); u = <- u; return 0;', 'move'),
        ('item', 'enum ObjectType { Item, User } struct Object(type: ObjectType); struct Item extends Object(type = ObjectType.Item); struct User(var inventory: Array[Item]) extends Object(type = ObjectType.User);',
         'val items = new Item[2]; items[0] = new Item(); val u = new User(<- items); u.inventory[1] = new Item(); return 0;', ''),
        ('clone', user,
         move + 'val x = u.copy(); return 0;', 'copy|method|type'),
        ('dictalias', 'struct D(d: Dict<String, Int>) {}',
         'val a = new D({"x":1}); val x = a.d; return 0;', 'field'),
        ('arrayOwner', user,
         'val xs = new User[2]; xs[0] = new User(new Int[4]); xs[0] = new User(new Int[8]); return 0;', ''),
        ('classalias', 'class A(x: Int) {} struct B(a: A) {}',
         'val a = new A(1); val b = new B(a); return 0;', 'move'),
        ('valclass', 'class C(x: Int) {}',
         'val a = new C(1); a = new C(2); return 0;', 'immutable'),
        ('arrayClass', 'class Item(id:Int) {}',
         'val items = new Item[2]; items[0]=new Item(1); items[0]=new Item(2); return 0;', ''),
        ('literal', user,
         'val items = [1,2,3]; val u = new User(<- items); return u.inventory[1] - 2;', ''),
        ('movedStructUse', user,
         move + 'val b = <- u; return u.inventory[0];', 'moved'),
        ('vector', 'struct Bag(xs: Vector[Int]) {}',
         'val xs = [1,2,3]; val bag = new Bag(<- xs); return bag.xs[0]-1;', ''),
        ('shared', 'struct Bag(s: Shared<Int>) {}',
         'val s = Shared(5); val bag = new Bag(<- s); return 0;', ''),
        ('tensor', 'struct Bag(x: Tensor<Double,2>) {}',
         'val x = new Tensor<Double,2>(2.0); val bag = new Bag(<- x); return 0;', ''),
        ('dictNested', 'struct Bag(d: Dict<String, Dict<String, Int>>) {}',
         'val d: Dict<String, Dict<String, Int>> = {"x": {"a":1}}; val bag = new Bag(<- d); return 0;', ''),
        ('itemMove', 'class Item(id: Int) {} struct Bag(items: Array[Item]) {}',
         'val items = new Item[2]; items[0] = new Item(1); val bag = new Bag(<- items); bag.items[0] = new Item(2); return 0;', ''),
        ('bodyInferred', 'struct Bag { val data = new Int[3]; }',
         'val bag = new Bag(); val other = bag; return 0;', 'move'),
        ('ownedMethod', user + 'class C { def consume(x: User): Int {return x.inventory[0];} }',
         move + 'val c = new C(); return c.consume(<- u)-7;', ''),
        ('tuple', 'struct Mixed(value: (Int, Array[Int])) {}',
         'return 0;', 'owned|tuple'),
        ('borrowed', 'struct Bag(xs: Array[Int]) {}',
         'val d = {"x": [1,2]}; val a = d["x"]; val b = new Bag(<- a); return 0;', 'move'),
        ('classField', 'class A(id: Int) {} class C(var a:A) {}',
         'val a = new A(2); val b = new C(<- a); b.a = new A(3); return b.a.id-3;', ''),
        ('arrayElement', 'class A(id: Int) {} struct C(a:A) {}',
         'val xs = new A[1]; xs[0] = new A(2); val c = new C(xs[0]); return 0;', 'indexed|move'),
        ('tempCall', user + 'def consume(u: User): Int { return 0; }',
         'return consume(new User(new Int[2]));', ''),
        ('classArrayAlias', 'class Item(id: Int) {}',
         'val x = new Item(2); val items = [x,x]; return 0;', 'move'),
        ('inferredDict', 'struct S { val d = {"x":1}; }',
         'val a = new S(); val b = a; return 0;', 'move'),
        ('structReassign', 'struct S(xs: Array[Int]) {}',
         'var u = new S(new Int[1]); val other = <- u; u = new S(new Int[2]); return 0;', 'moved'),
        ('loop', user + 'def one(i:Int): Int {val u = new User(new Int[4]); u.inventory[1]=i; u.inventory = new Int[2]; return 0;}',
         'for(i <- 0 until 100) {one(i);} return 0;', ''),
        ('nestedArray', 'struct Bag(xs: Array[Array[Int]]) {}',
         'val xs = [[1,2],[3,4]]; val bag = new Bag(<- xs); return 0;', ''),
        ('nestedStructMove', user + 'struct C(var current: User) {}',
         'val obj = new C(new User(new Int[2])); obj.current = new User(new Int[4]); return 0;', ''),
        ('mutableArray', '',
         'var items = new Int[2]; items = new Int[4]; items[3] = 42; return items[3] - 42;', ''),
        ('fieldAliasClass', 'class A(id: Int) {} class C(var a:A) {}',
         'val a = new C(new A(3)); val b = new C(new A(1)); b.a = a.a; return 0;', 'field'),
        ('selfMoveField', 'class A(id: Int) {} class C(var a:A) {}',
         'val a = new C(new A(3)); a.a = <- a.a; return 0;', 'field'),
        ('tensorAlias', 'struct Bag(x: Tensor<Double,2>) {}',
         'val x = new Tensor<Double,2>(2.0); val bag = new Bag(x); return 0;', 'move'),
        ('classDict', 'class Bag(var d: Dict<String, Int>) {}',
         'val d = {"x":1}; val bag = new Bag(<- d); bag.d = {"y":2}; return 0;', ''),
        ('structLiteral', user,
         'val xs = [new User(new Int[2]),new User(new Int[3])]; return 0;', ''),
        ('classArrayMove', 'class Item(id: Int) {} struct Bag(items: Array[Item]) {}',
         'val xs = [new Item(1),new Item(2)]; val bag = new Bag(<- xs); return 0;', ''),
        ('freeMoved', user,
         move + 'free(items); return 0;', 'moved'),
        ('dictMoved', '',
         'val a = new Int[2]; val d = {"a": <- a}; return 0;', ''),
        ('dictMovedLiteral', '',
         'val a = [1,2]; val d = {"a": <- a}; return 0;', ''),
        ('dictMovedClass', 'class C(x:Int) {}',
         'val a = new C(2); val d = {"a": <- a}; return 0;', ''),
        ('dictNestedAlias', '',
         'val a = {"b":4}; val d = {"a":a}; return 0;', 'move'),
        ('dictNestedMove', '',
         'val a = {"b":4}; val d = {"a": <- a}; return 0;', ''),
        ('dictInsert', '',
         'val a = [2,4]; val d = {"x":[1,3]}; d["a"] = <- a; return 0;', ''),
        ('dclass', 'class C(x:Int) {}',
         'val a = new C(3); val d = {"a":a}; return 0;', 'move'),
        ('darray', '',
         'val a = new Int[2]; val d = {"a":a}; return 0;', 'move'),
        ('dictGet', 'struct Bag(xs: Array[Int]) {}',
         'val d = {"a":[3,4]}; val b = new Bag(d.get("a")); return 0;', 'dictionary'),
        ('classMove', 'class C(x:Int) {}',
         'val a = new C(2); val b = <- a; return b.x-2;', ''),
        ('nestedMove', user,
         'val u = new User(new Int[2]); val v = new User(new Int[1]); u.inventory = <- v.inventory; return 0;', 'field'),
        ('valInt', '',
         'val x=1; x=2; return 0;', 'immutable'),
    ]


def check(compiler, folder, declarations, body, diagnostic):
    path = folder / "case.t"
    ir = folder / "case.ll"
    path.write_text(f"{declarations}\ndef main(): Int {{ {body} }}\n", encoding="utf-8")
    built = subprocess.run([compiler, "--leak-check", "--emit-ir", "-o", ir, path],
                           capture_output=True, timeout=30)
    errors = built.stderr.decode("utf-8", errors="replace")
    if diagnostic:
        if (built.returncode != 1 or "cannot hold the owned field" in errors
                or not re.search(r":\d+:\d+: error: .*(" + diagnostic + ")", errors, re.I)):
            raise RuntimeError(f"expected type error /{diagnostic}/, got {built.returncode} {errors}")
        return
    if built.returncode:
        raise RuntimeError(f"compiler returned {built.returncode} {errors}")
    result = subprocess.run([compiler, "--run-ir", ir], env=dict(os.environ, CSEC_LEAK_CHECK="1"),
                            capture_output=True, timeout=30)
    if result.returncode or b"csec-leak-check: 0 block(s), 0 byte(s) not freed" not in result.stderr:
        raise RuntimeError(f"execution returned {result.returncode} {result.stderr!r}")


def main():
    compiler = Path(sys.argv[1] if len(sys.argv) > 1 else "x64/Debug/tess.exe").resolve()
    failures = 0
    for count, (name, declarations, body, diagnostic) in enumerate(cases(), 1):
        with tempfile.TemporaryDirectory() as folder:
            try:
                check(compiler, Path(folder), declarations, body, diagnostic)
            except (RuntimeError, subprocess.TimeoutExpired) as error:
                failures += 1
                print(f"{name}: {error}")
    print(f"{count - failures}/{count} passed")
    return int(bool(failures))


if __name__ == "__main__":
    sys.exit(main())
