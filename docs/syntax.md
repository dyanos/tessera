# Tessera Syntax Overview

This document summarizes the current Tessera syntax supported by the compiler
prototype. The language is still experimental, so this file describes the
implemented surface rather than a stable specification. For the normative
grammar, see [grammar.md](grammar.md).

| Task | Start here |
|---|---|
| Run a function during compilation | [Constant evaluation](#constant-evaluation) |
| Describe effects and complexity | [Optional function metadata](#optional-function-metadata) |
| Prove a precondition or postcondition | [Contracts and verification](#contracts-and-verification) |
| Reduce a borrowed slice without copying the slice | [Read-only tensor views](#read-only-tensor-views) |
| Generate an expression based on argument types | [Typed expression macros](#typed-expression-macros) |

## Files And Entry Point

Source files use the `.t` extension (`.csec` is still accepted). The native compiler accepts
`def main(args: Array[String]): Int` for [command-line arguments](#process-arguments)
or a zero-argument entry point:

```ts
def main(): Int {
    return 0;
}
```

A bare `tess app.t` compiles straight to a native executable (`--emit-exe`
is the default output mode); `--static` links the runtime into the binary so it
needs no `System.Native` shared library beside it. `--emit-ir`, `--emit-obj`,
and `--run`/`--run-ir` select the other output modes. `tess --run app.t -- args`
compiles the program in memory (JIT), runs it, and exits with its status; a first
line starting with `#!` is ignored, so a source file can be run as a script. `-g` adds debug information
(function names and the source line of every statement; CodeView and a `.pdb` on
Windows, DWARF elsewhere), so debuggers can set breakpoints and step by line.

## Declarations

### Constant evaluation

`constexpr def` makes a function eligible for compile-time evaluation.
An ordinary call can still use runtime arguments. Both `constexpr val` and
`constexpr(expr)` require a compile-time result.

```ts
constexpr def square(x: Int): Int = x * x

def main(): Int {
    constexpr val n = square(5);
    println(constexpr(n + 1));
    return 0;
}
```

This prints `26`. The compiler evaluates `square(5)` and then `n + 1`.
In a function with a runtime parameter `x: Int`, the choice of call site matters.

| Expression | Behavior |
|---|---|
| `val y = square(x);` | Calls the function with the runtime value of `x`. |
| `constexpr val y = square(x);` | Reports `CE_NONCONST` because the initializer needs `x` at compile time. |
| `constexpr(square(5))` | Produces the integer `25` during compilation. |

Only the selected branch of an `if` and the necessary operands of `&&` and
`||` are evaluated. See the [evaluation rules and limits](../LANGUAGE_SPEC.md#required-constant-evaluation).

### Local bindings

Variables are declared with `val` or `var`. Use `val` for single-assignment
bindings and `var` for values that are reassigned:

```ts
val count: Int = 3;
var scale: Double = 0.5;
val label: String = "run";
scale = scale + 1.0;
```

Both forms use the same storage rules. Storage depends on the value's type
and how it is created. A local scalar can use a register or stack storage.
A `val` can hold a reference to a heap object, such as the result of `new` on a
reference class.

The type annotation is optional when the declaration has an initializer whose type is known: the
variable (or constant) then takes the initializer's type.

```ts
val n = 3;                    // Int
val big = 3000000000;         // Long (does not fit an Int)
val ratio = 0.5;              // Double (a plain decimal literal is a Double; 0.5f is a Float)
val name = "run";             // String
val done = n > 2;             // Bool, also for mixed Int/Long comparisons
val total = sumAll(xs);       // the function's declared return type
val ages = {"alice": 30};     // Dict<String, Int>
var hits = ages["alice"] + 1; // Int, the dictionary's value type
```

An annotation is still required when there is nothing to infer from, e.g. an empty
array `val xs: Array[Int] = [];` or dictionary `val d: Dict<String, Int> = {};`, and it wins over the initializer's type
(`val wide: Long = 1`).

Function-typed `val` bindings require an initializer by default. For example,
write `val f: (Int) => Int = [=](x: Int) -> { return x * 2; };`.
Use [the experimental compiler option](../LANGUAGE_SPEC.md#165-function-typed-val-bindings)
`--experimental-deferred-lambda` to allow a separate assignment.

Other eligible typed locals can be initialized once after declaration. All paths
reaching a read must have assigned the value. A `var` still needs an initializer.

```ts
val n: Int;
if (ready) { n = 1; } else { n = 0; }
```

Functions use `def` with typed parameters and return type:

```ts
def add(left: Int, right: Int): Int {
    return left + right;
}
```

Parameters may have default values, and a call may name its arguments. A default is
evaluated at each call that leaves the argument out; named arguments follow the
positional ones, in any order. This works for functions, methods, constructors and
`object` functions:

```ts
def scale(x: Int, factor: Int = 2, offset: Int = 0): Int = x * factor + offset

scale(5);                         // 10
scale(5, offset = 1);             // 11
scale(x = 2, offset = 4, factor = 10);
class Box(width: Int, height: Int = 1) { def area(pad: Int = 0): Int = (width + pad) * (height + pad) }
new Box(width = 2, height = 5).area();
```

A default may not refer to the other parameters, and a parameter after one with a
default needs one too.

External native functions can be declared with `external def`:

```ts
external def puts(message: String): Int;
```

Native library metadata can be attached with attributes:

```ts
[@DllImport("legacy_stdio_definitions.lib", "puts")]
external def nativePuts(message: String): Int;

def main(): Int {
    nativePuts("hello");
    return 0;
}
```

Static/import libraries can be linked either from the command line or from
source attributes. A declaration takes one attribute:

```sh
tess --emit-exe app.t -o app.exe --link-path ./native/lib --link-lib mymath.lib
tess --emit-exe app.t -o app --link-path ./native/lib --link-lib libmymath.a
```

```ts
[@StaticLibraryImport("mymath.lib", "native_add")]
external def nativeAdd(left: Int, right: Int): Int;

[@CppImport("mymath.lib", "double Math::cos(double)", "msvc")]
external def mathCos(value: Double): Double;

def main(): Int {
    println(nativeAdd(2, 3));
    return 0;
}
```

On Windows, pass `.lib` files. On Unix-like platforms, pass `.a`, `.so`,
`-lname`, or a direct library path. `StaticLibraryImport` links the library and
declares the external symbol at the same time; `LinkLibrary` only adds a link
input, and `LinkPath("dir")` adds a library search path. `CppImport` receives a C++ function signature and generates an ABI
mangled symbol name. The optional third argument is `msvc` or `itanium`; when it
is omitted, the current platform default is used.

For inspection, the compiler can print generated names directly:

```sh
tess --mangle msvc "int add(int, int)"
tess --mangle itanium "double Math::cos(double) const"
```

## Optional function metadata

Place any of these four clauses after the parameters and optional return type, before
`{` or `=`. Each can appear once, in any order, alongside contracts or between
`[% ... %]` blocks. They also work on methods with bodies.

```ts
def keep(n: Int): Int
    requires n >= 0
    ensures result == n
    effects {}
    cost O(1)
    memory O(1)
    parallelizable
{
    return n;
}

def plain(n: Int): Int { return n; }
def fast(n: Int): Int cost O(1) = n;
def main(): Int { return keep(7); }
```

`plain` leaves effects unspecified. `keep` explicitly lists none. A nonempty list
such as `effects { IO, Random }` uses distinct, case-sensitive names.
Time and memory bounds can use names, unsigned decimal integers, `+`, `*` and parentheses,
as in `cost O((n + 1) * m)`. The names are documentation symbols.
`parallelizable` marks a candidate for parallel execution.

Keep metadata outside `[% ... %]`. For example, `[% requires n >= 0 %] cost O(n)`
is valid. A second `cost` clause, `cost O(0x10)`, or `parallelizable()` is rejected.

The compiler checks metadata syntax only. These claims are unverified and have no effect
on execution, optimization or contract proofs. Omitting any clause leaves that
property unknown. The words remain identifiers elsewhere, including the parameter
and both uses of its value in `def f(cost: Int): Int requires cost > 0 cost O(cost) = cost;`.

## Contracts And Verification

Functions can state what they need (`requires`) and promise (`ensures`, where `result` is the
returned value). Loops can state `invariant`s and a `decreases` measure. `tess --verify` uses
Z3 to check these claims and reports a counterexample when the solver finds one.

```ts
def average(a: Int, b: Int): Int
    ensures a <= b implies (a <= result and result <= b)
{
    return (a + b) / 2;     // error: 'a + b' may overflow Int  (a = 2147483647, b = 1)
}

def countdown(n: Int): Int
    requires n >= 0
    ensures result == 0
{
    var i = n;
    while (i > 0) invariant i >= 0 decreases i {
        i = i - 1;
    }
    return i;
}

def main(): Int {
    val m = average(2, 8);
    assert(m >= 2, "average is in range");   // also checked when the program runs
    return 0;
}
```

Long specifications go in a `[% ... %]` block between the signature and the body; everything in
it is specification only. Clauses can be named, and `decreases` on a function proves that its
recursion ends:

```ts
def fact(n: Int): Long
[%
    requires 0 <= n and n <= 20
    ensures positive: result >= 1
    decreases n
%]
{
    if (n == 0) { return 1; }
    return n * fact(n - 1);
}
```

A top-level `[% ... %]` declares specification functions (their body is their definition) and
lemmas (facts proved once and used by calling them in ghost code); a `[% ... %]` statement in a
body is ghost code that only the verifier runs:

```ts
[%
    def tri(n: Int): Int [% requires n >= 0; decreases n %] {
        return if (n == 0) { 0 } else { n + tri(n - 1) };
    }
    lemma triFormula(n: Int) [% requires n >= 0; ensures 2 * tri(n) == n * (n + 1); decreases n %] {
        if (n > 0) { triFormula(n - 1); }
    }
%]

def closedForm(n: Int): Int [% requires 0 <= n and n <= 1000; ensures result == tri(n) %] {
    [% triFormula(n); %]
    return n * (n + 1) / 2;
}
```

It also reports division by zero, `if` conditions that are always true or false, calls that break
a callee's `requires`, and contradictory `requires`. By default every integer operation must stay
in its type's range; `--verify-wrap` uses wrap-around arithmetic instead. The clauses are not
compiled. See [building with Z3](../LANGUAGE_SPEC.md#125-building-with-z3).

### Tensor shape contracts

In `requires` and `ensures`, `extent(a, 0)` reads the first axis length of a read-only
tensor parameter as a `Long`. The axis must be a zero-based decimal integer literal
within the tensor's rank. In `ensures` you can also read the axes of a tensor `result`.

```ts
def flip(a: &Tensor<Double, 2, 3>): Tensor<Double, 3, 2>
    ensures extent(result, 0) == extent(a, 1)
    ensures extent(result, 1) == extent(a, 0)
{
    return transpose(a);
}
```

Replacing `transpose(a)` with `a + 0` preserves the element count but leaves the
shape at 2 × 3. The verifier checks the returned expression and finds the wrong
axis lengths. A shape proof says nothing about the order or values of the elements.

Use `extent` in safe, synchronous, non-overloaded top-level functions with a body.
Calls must be direct. The [matrix product](../examples/tensor_shape_contracts.csec)
shows how `requires` constrains the caller. Standard `--verify` handles unit-step
slices and reshapes with at most one unknown input axis. Add
`--experimental-verify-shapes` for [multiple unknown reshape axes](../examples/tensor_shape_reshape.csec),
symbolic products or divisors, strided slices and prefix or suffix broadcasting.
An unsupported shape proof or solver timeout fails verification as inconclusive.
See the [full rules](../LANGUAGE_SPEC.md#1211-tensor-shape-contracts).

## Primitive Types

Common scalar types include:

- `Int`, `Long` (also `Short`, `Byte`)
- Signed integers: `i8`, `i16`, `i32`, `i64`, `i128`, `i256`, `i512`, `i1024`
- Unsigned integers: `ui8`, `ui16`, `ui32`, `ui64`, `ui128`, `ui256`, `ui512`, `ui1024`
- `Double`, `Float` (`Real` is a `Double`)
- `Bool` (also spelled `Boolean` or `bool`)
- `Char`
- `String`
- `Nat`, an arbitrary-precision natural number
- `Unit`, the type of a function with no `: Type`

For [fixed-width integers](../LANGUAGE_SPEC.md#5-fixed-width-integers-and-booleans),
the suffix gives the width in bits. A literal must fit its declared type.
For example, `val x: ui8 = 255` is valid and `val y: ui8 = 256` is rejected.
Use explicit conversions such as `ui16(x)` to change widths.

## Expressions

The compiler supports standard arithmetic, comparison, boolean, bitwise, and
assignment-style expressions:

```ts
val a: Int = 2 + 3 * 4;
val b: Bool = a >= 10 and a != 0;
val c: Int = (a << 1) | 1;
```

Supported boolean operators include `and`, `or`, and `xor`; `&&` and `||` are the
same as `and` and `or`. `implies` and `iff` are also available, mainly for contracts.

Precedence, from loosest to tightest:

| Level | Operators |
| --- | --- |
| assignment, `match` | `=` `<-` `+=` `-=` `*=` `/=` `%=` `**=` `<<=` `>>=` `&=` `\|=` `^=`, `e match { ... }` |
| fallback | `??` (groups to the right) |
| pipeline | `>>\|` `<<\|` |
| or | `or` `implies` |
| and | `and` |
| bitwise or | `\|` |
| xor | `xor` `^` |
| bitwise and | `&` |
| equality | `==` `!=` `iff` `is` |
| comparison | `<` `<=` `>` `>=` `in` `notin` `subset` `superset` `properSubset` `properSuperset` |
| shift | `<<` `>>` |
| additive | `+` `-` `union` `diff` `without` `symdiff` |
| multiplicative | `*` `/` `%` `**` `@` `inner` `outer` `tensor` `intersect` `div` `mod` |
| prefix | `<-` `&` `&mut` `await` `async` `go` `++` `--` |
| postfix | `.member` `(...)` `[...]` `?` `++` `--` |
| unary | `-` `+` `!` `~` (applied to the postfix chain: `!s.isEmpty()`) |

`and` binds looser than `|`, so `a | b and c` is `(a | b) and c`. `**` is at the level of `*`
and groups to the left: `2 ** 3 ** 2` is `(2 ** 3) ** 2`, and `-2 ** 2` is `4`. Use parentheses
where that is not what you mean.

A decimal literal (`0.5`, `1e-3`) is a `Double`. Where a `Float` is expected — a
`Float` variable, parameter or return value, or the other operand of a `Float` — a
literal expression is evaluated as a `Float`; `0.5f` is a `Float` anywhere.

String literals are inferred as `String`. If either side of `+` is `String`,
the other primitive value is converted with the runtime `toString` path:

```ts
val message = "score=" + 4 + ", ok=" + true;
```

Plain string literals are Unicode by default. `u"..."` is accepted as an
explicit Unicode string prefix, and `r"..."` creates a raw regular-expression
literal for `match` patterns:

```ts
val route = request match {
    case "GET / HTTP/1.1" => "home";
    case r"^GET /users/[0-9]+ HTTP/1\.[01]" => "user";
    case u"GET /안녕 HTTP/1.1" => "hello";
    case _ => "not_found";
};
```

Implemented `String` members include:

```ts
text.length;
text.size();
text.count();
text.isEmpty();
text.contains("needle");
text.startsWith("prefix");
text.endsWith("suffix");
text.indexOf("needle");
text.substring(1, 3);
text.charAt(0);
text.toUpper();
text.toLower();
text.trim();
text.toString();
```

## Classes, Overloading, And Overriding

Use `partial class` or `partial struct` to split methods across imported files. Mark every declaration and keep constructor, bases and fields together in one part. See [partial types](../LANGUAGE_SPEC.md#partial-types).

Classes and structs store constructor parameters as fields. Use `var` for
fields you will update. An omitted modifier means `val`. A default value can
be supplied for either kind of constructor field. In the body, `val id: Int;`
adds a required final constructor argument. Required arguments must precede
defaults. A body `var` always needs an initializer.

A class or struct may contain nested classes and structs. For example,
`class Graph { struct Edge(weight: Int) {} }` exposes `new Graph.Edge(3)`.
Inside `Graph`, use `new Edge(3)`. A nested instance does not capture a
`Graph` instance.

```ts
class Player(val id: Int, var level: Int = 1) {
    var health: Int = 100;
    val maxHealth: Int = 100;
}

struct Position(var x: Int, var y: Int, zone: Int = 0);
```

For a player created with `new Player(7)`, you can assign to `level` and
`health`. The fields `id` and `maxHealth` are read-only. The same rule makes
`zone` read-only in `Position`.

Methods can be overloaded by parameter types.

```ts
class Formatter() {
    def show(value: Int): Int {
        return value + 1;
    }

    def show(value: String): String {
        return value + "!";
    }
}
```

Subclasses can override a superclass method with the same parameter signature:

```ts
class Child extends Formatter {
    override def show(value: String): String {
        return "child=" + value;
    }
}
```

Functions, methods, and operators can be overloaded by parameter types. A call picks the exact
match; failing that, the overload that needs the least numeric widening (`Int` -> `Long` ->
`Double`), so `v * 2` prefers `operator *(k: Long)` over `operator *(k: Double)` and `lit(1)` picks
`lit(v: Long)`. A keyword can name a method and be used after `.` (`frame.filter(...)`,
`xs.map(...)`). Classes and structs may refer to each other in any order.

Operator overloads are declared as `def operator <op>(...)` inside a class or struct.
For example, `counter + 4` calls `counter.operator+(4)`:

```ts
class Counter() {
    def operator +(right: Int): Int {
        return right + 1;
    }
}
```

A unary operator (`-`, `+`, `!`, `~`) is overloaded by an `operator` method without parameters,
next to the binary form of the same operator:

```ts
struct Money(cents: Long) {
    def operator -(): Money = new Money(0 - cents)          // -m
    def operator -(o: Money): Money = new Money(cents - o.cents)  // m - n
}
```

## Structs

A `struct` declares a value type — its fields are copied field-by-field on
assignment or argument passing, like a C struct. Structs may declare methods:

```ts
struct Point(x: Int, y: Int) {
    def sum(): Int = x + y
}

def main(): Int {
    val p: Point = new Point(3, 4);
    val q: Point = p;          // copy: p and q are independent
    return p.sum() + q.sum();  // both still usable
}
```

A `class`, by contrast, is a reference type with identity (see *Memory And
Ownership*).

A struct or class without methods or extra fields may leave out its body:

```ts
struct Point(x: Int, y: Int)
class Box(value: Int);
```

A struct can extend one other struct. Supply the parent's arguments by name after
`extends`. Place any `implements` clause after the parent.

```ts
enum ObjectType { Other, User }
struct Object(type: ObjectType);
struct User(id: Int) extends Object(type = ObjectType.User) {}

def main(): Int {
    val u = new User(7);
    val v = u.copy(id = 8);
    if (v.type == ObjectType.User) { return v.id; }
    return 0;
}
```

Both values have the same read-only `type`. Only `id` is an argument of `new User`
and the generated `copy`. Qualifying the variant as `ObjectType.User` distinguishes
it from the struct named `User`.

For a parent `struct Base(x: Int)`, the declaration
`struct Child(y: Int, x: Int) extends Base` forwards `x` by name. The order of
the child's parameters does not affect the value that parent methods read.

## Multiple Return Values And Destructuring

A function can return several values by declaring a tuple return type and
listing the values after `return`:

```ts
def load(): (Int, Int, Int) {
    return 10, 20, 12;
}
```

The result is unpacked at the call site by listing the destination names, without
`val`. Use `_` to ignore a component:

```ts
def main(): Int {
    a, b, c = load();      // binds a, b, c
    q, _ = divmod();       // ignore the second value
    return a + b + c + q;
}
```

`val q, r = divmod();` is not accepted.

## Memory And Ownership

Tessera uses a Rust-lite ownership model that is **strict by default**: values of
an *owned* (non-copy) type must be explicitly moved with `<-` or borrowed with
`&`/`&mut` — you cannot silently make a second owner. Pass `--no-strict-ownership`
to fall back to the earlier box-only checking for unmigrated code.

**Copy types** are duplicated freely with no marker: the scalar primitives
(`Int`, `Long`, `Float`, `Double`, `Bool`, `Char`, …), `String` (immutable and
shared), references, function values, and value `struct`s.

**Owned types** are affine and must move or be borrowed: reference `class`es,
arrays/vectors, `box T`, and the owned container/smart-pointer generics
(`Shared`, `Weak`, …).

```ts
class Account(balance: Int) { def balance(): Int = balance }

def peek(acct: &Account): Int = acct.balance()   // borrow (read-only)
def close(acct: Account): Int = acct.balance()   // takes ownership (consumes)

def main(): Int {
    val acct: Account = new Account(100);
    val a = peek(&acct);        // borrow: acct stays owned, still usable
    val b = close(<- acct);     // move: ownership transferred; acct is gone now
    // using `acct` here => compile error: "use of moved value 'acct'"
    return a + b;
}
```

- `<- x` moves the owned value `x` (the source is consumed).
- `&x` / `&mut x` borrow `x`; a borrow is a temporary reference that must not
  outlive the value. Member access, indexing, and method calls auto-deref a
  borrowed receiver (`ref.field`, `ref[i]`, `ref.method()`).
- A **temporary** (a literal, `new X()`, a call result, a computed value) is an
  rvalue with no other owner, so it moves implicitly — only a *named* owned
  local needs an explicit `<-`.

**Explicit heap ownership** is available through `box T`:

```ts
var b: box Int = 7;      // owns a heap Int
var c: box Int = clone(b); // deep copy; b is still valid
val n = consume(<- b);   // move b into consume()
free(c);                 // release c's memory early
```

`clone(x)` produces a fresh owned copy; `free(x)` consumes and releases a named heap value.
Automatic scope-exit destruction covers `box`, `Tensor`, `Shared`, and `Weak`, and a class
instance made by `new` and held by a local that stays its only owner: it is freed when the
local's scope ends (also on `return` and `break`), unless it was moved away with `<-` or freed —
a drop flag makes a value moved on some paths only freed exactly once. A local that is captured by
a lambda, put in an array, or stored without `<-` is not freed automatically. The fields of a freed
object are not freed with it, and arrays/vectors are still released with `free(x)`.

A lambda that outlives the function creating it — returned, directly or through a local, or
stored in an object, array or field — keeps its captured values on the heap. Such a lambda must
capture by value (`[=]`); a `[&]` lambda that escapes is a compile-time error.

**Shared / Weak** provide reference counting for shared ownership:

```ts
val s = Shared(42);   // strong count 1
val s2 = s.clone();   // retains (strong count 2)
val w = Weak(s);      // non-owning handle
val value = s.get();  // read the payload
val maybe = w.get();  // payload while a strong owner is alive, else a zero value
```

The control block is freed only when both the strong and weak counts reach
zero, so a `Weak` edge can break an ownership cycle.

Use `unsafe def` or `unsafe { ... }` to dereference a raw pointer.

## Absolute memory access

Declare each range in the file that uses it. The arguments are its base
address, byte length, unsigned access type and permission. Use `ro` for
reads, `wo` for writes or `rw` for both. Pass the matching policy file
with `--memory-map <file>`. The [policy example](absolute-memory-design.md)
illustrates these declarations. The addresses below require a corresponding
mapping on the target.

```ts
import std.memory;

unsafe region Status = std.memory.mmio(0x40001000, 4, ui32, ro);
unsafe region Tx = std.memory.mmio(0x40001004, 4, ui32, wo);
unsafe region Buffer = std.memory.ram(0x20000000, 256, ui32, rw);

def status(): ui32 {
    unsafe access(Status) {
        return Status.read(0x40001000);
    }
}

def send(value: ui32) {
    unsafe access(Tx) {
        Tx.write(0x40001004, value);
    }
}

def sample(addr: ui64): ui32 {
    unsafe access(Buffer) {
        val p = Buffer.ptr(addr);
        return p.readVolatile();
    }
}
```

Each address is absolute. The last complete `ui32` in `Buffer` starts at
`0x200000FC`. Both `Buffer.ptr(4)` and `Buffer.ptr(0x200000FE)` are invalid.
An ordinary `unsafe` block or function grants no region access.
See [region pointer lifetime](memory-management.md#region-pointers).

## Asynchronous Functions

An `async def` declares an asynchronous function; `await` (a prefix operator)
suspends until an awaited async result is ready and is valid only inside an
`async def`:

```ts
async def fetch(): Int = 42
async def run(): Int {
    val x: Int = await fetch();
    return x;
}
def main(): Int {
    return run();
}
```

The ownership rule extends across suspension points: a borrow (`&`/`&mut`) may
not be held live across an `await`, because after suspension another task could
mutate or drop the borrowed value. End the borrow before awaiting. Calling an
`async def` directly still runs it synchronously, and awaiting its (non-future)
result yields the value. For real concurrency use `async f(x)`, which runs the
call in a microthread and yields a `Future<T>` to `await` (see *Processes*
below).

## Processes (Erlang-Style Microthreads)

Lightweight processes are spawned with `spawn` and communicate only by message
passing. Each process has its own stack and a private FIFO mailbox of `Int`
messages; processes share nothing. The builtins come from the standard library
module `std.microthread` (see *Standard Library* below and `LANGUAGE_SPEC.md`).

```tessera
import std.microthread

def main(): Int {
    val parent = self();
    val worker = spawn([=]() -> {
        val n = receive();          // blocks this process only
        send(parent, n * 2);
        return 0;
    });
    send(worker, 21);
    return receive();               // 42
}
```

| Builtin | Meaning |
| --- | --- |
| `spawn(f): Int` | Start a process running `f`; returns its pid. `f` is a zero-parameter `[=]` lambda literal or the name of a zero-parameter function. |
| `self(): Int` | Pid of the current process (`main` is pid 1). |
| `send(pid, msg: Int): Int` | Append `msg` to `pid`'s mailbox. Returns 1, or 0 if `pid` is no longer alive (not an error). |
| `receive(): Int` | Take the oldest message, blocking while the mailbox is empty. |
| `receiveTimeout(ms, fallback): Int` | Like `receive`, but returns `fallback` if nothing arrives within `ms` milliseconds (Erlang's `after`). |
| `yield(): Int` | Let other runnable processes run. |
| `isAlive(pid): Boolean` | Whether `pid` has not finished yet. |
| `monitor(pid, tag: Int): Int` | Deliver `tag` to the caller when `pid` exits (immediately if it already has). |
| `mailboxSize(): Int` | Number of messages waiting for the current process. |
| `processCount(): Int` | Number of live processes, including the caller. |
| `joinProcesses(): Int` | Run other processes until none can make progress; returns how many are still alive (blocked forever). |

Semantics:

- **Share nothing.** A spawned lambda's by-value captures are copied into the
  new process when it is spawned, so later changes on either side are not
  visible to the other. `spawn` rejects `[&]` lambdas, lambdas with
  parameters, and closure-valued variables (pass the lambda literal directly).
- **Scheduling.** Cooperative and M:1: all processes run on the OS thread that
  spawned them, switching only at `receive`/`receiveTimeout` (with an empty
  mailbox), `yield`, `joinProcesses`, and process exit. A process that loops
  without doing any of these keeps the others from running. Processes are run in
  FIFO order. (Fibers on Windows; an assembly stack switch on x86-64/arm64 Linux and
  macOS, `ucontext` on other POSIX targets; 512 KiB reserved stack
  per process.)
- **Lifetime.** When `main` returns the program exits, even if other processes
  are still alive; call `joinProcesses()` first to let them finish. If every
  process is blocked in `receive` with no timeout pending, the runtime reports
  `deadlock` and exits with code 70.
- Without `import std.microthread` these names are ordinary identifiers.

### `go`, `async`, and `await`

`go f(args)` runs a call in a new microthread and discards its result (it yields
the new pid). `async f(args)` does the same but yields a `Future<T>`; `await`
blocks the current microthread until the future is ready and yields the `T`.
Arguments are evaluated immediately in the caller and copied into the task.

```tessera
def square(n: Int): Int = n * n

def main(): Int {
    val a = async square(6);
    val b: Future<Int> = async square(7);
    go square(1);                 // fire and forget
    return await a + await b;     // 85
}
```

`await` of a non-future value is only allowed inside an `async def` (which still
runs synchronously when called). The operand of `go`/`async` must be a call of a
named function and may not take borrows.

## Standard Library

Browse the [standard library API reference](api/README.md) for module examples,
function signatures, overloads and resource lifetimes.

`import a.b.c` also searches the standard-library roots (`lib/` next to the
compiler runtime, `--lib-path <dir>`, and `TESS_LIB_PATH` / `CSEC_LIB_PATH`).

With `import std.dataframe = df;`, call `df.readParquet(...)`. Unmarked
functions also keep their unqualified names. A [file-scoped function](module-api.md)
declared with `public def` requires an alias outside its file. A `private def`
is visible only inside its file. A variable that shares the alias name keeps its own members, and
string literals and comments are left as they are (LANGUAGE_SPEC.md 1.1).

The shipped modules live in `lib/std`:

| Module | Highlights |
| --- | --- |
| [`std.tui`](tui.md) | ANSI terminal controls, colors, progress bars and menu items |
| `std.microthread` | `spawn`, `send`, `receive`, `receiveTimeout`, `self`, `yield`, `monitor`, `joinProcesses` |
| `std.thread` | `threadStart(lambda)`, `threadJoin`, `mutexNew/Lock/TryLock/Unlock`, `atomicNew/Add/Get/CompareExchange`, `channelNew/Send/Receive/ReceiveTimeout/Closed/Close/Free` |
| `std.dataframe` | Polars-style: `readParquet`, `scanParquet`, `col`, `lit`, `when`, `len`; `DataFrame.filter/select/withColumns/groupBy().agg/sort/join/unique/describe`; `LazyFrame.collect/explain` (LANGUAGE_SPEC.md §8) |
| `std.process` | `runCommand`, `commandOutput`, `startProcess`, `waitProcess`, `killProcess`, `currentProcessId` |
| `std.random` | `random`, `randomInt`, `randomNormal`, `setRandomSeed`; `newRng(seed)` with `uniform`, `int`, `normal`, `chance` (xoshiro256**) |
| `std.autodiff` | forward-mode automatic differentiation: `Dual` numbers, `dsin`/`dexp`/`dlog`/`dsqrt`/`dpow`/`dtanh`/`dsigmoid`, `derivative`, `gradient2`/`gradient3`, `newton` |
| `std.math.natural` | `natDiv`, `natMod`, `natPow`, `natGcd`, `natLcm`, `natSqrt`, `isPrime`, `factorial`, `binomial`, `fibonacci` |
| `std.math.real` | `pi()`, `euler()`, `approxEqual`, `hypot`, `cbrt`, `nthRoot`, `logBase`, ... |
| `std.math.complex` | `imaginaryUnit()`, `complex`, `conj`, `cabs`, `carg`, `cexp`, `clog`, `csqrt`, `cpowInt`, `cpow`, `csin`, `ccos` |
| `std.logic` | `prop`, `intVar`, `intVal`, `forAll`, `exists`; `isValid`, `counterexample`, `model`, `equivalent` (Z3); proof kernel `assume`, `impIntro`, `modusPonens`, `andIntro`, ..., `decide` (LANGUAGE_SPEC.md §13) |
| `std.math.algebra` | `integersMod(n)` (Z/nZ), `primeField(p)` (GF(p), p must be prime), `F.x()` (GF(p)[x]), `galoisField(p, k)` (GF(p^k)); elements use `+ - * / % **`, unary `-`, `==` (LANGUAGE_SPEC.md §11) |
| `std.symbolic` | `sym("x^2+1")`, `diff`, `integrate`, `expand`, `simplify`, `subst`, `solve`, `evalAt`, `symText`, `symLatex` |
| `std.pipe` | `pipeNew`, `pipeWriteLine`, `pipeReadLine`, `pipeClose`, `pipeAtEnd`; `pipeOpenProcess(cmd)` with `processWriteLine`/`processReadLine`/`processFinish` |
| `std.shared` | `sharedNew(bytes)`, `sharedOpen(name, bytes)`, `sharedGet/SetLong`, `sharedAddLong`, `sharedRead/WriteString`, `sharedLock/Unlock` |
| `std.mail` | `mailSender(box, name)`, `mailReceiver(box)`, `mailSend`, `mailReceive`, `mailReceiveTimeout`, `mailLastSender`, `mailLastTag` |
| `std.io` | `openRead`, `readChunk`, `lastReadCount`, `releaseChunk`, `mapFile`, `mappedBytes`, `mappedSize`, `fileSize`, `parseInt` |
| `std.json` | `parseJson`, `jsonObject`, `jsonArray`; `Json.getString/getLong/getDouble/getBool/has/kind/length/key/get/copy/set/push/remove/toString/pretty`; `jsonQuote`, `jsonKey` (LANGUAGE_SPEC.md §9) |
| `std.net` | `tcpConnect`, `tcpListen`, `tcpAccept`, `tcpSend`, `tcpReceive`, `tcpClose` |
| `std.http` | `httpRequest(method, url).header/bearer/json/timeout.send/open`, `httpGet`, `fetchText`, `fetchJson`, `download`; `nextLine`, `nextEvent` (SSE); `htmlTitle`, `htmlToText`, `htmlLinks`, `urlResolve`, `urlEncode`, `urlHost` |
| `std.openai` | `openai(base, key, model)`, `openaiFromEnv()`; `newChat().system/user/tool/temperature`; `complete`, `stream`, `ask`, `embeddings`, `models`; tool calls via `assistant(result)` + `toolResult(id, output)` |

Pipes, shared memory, and mail work between OS threads and microthreads, and named
shared memory and mailboxes also work between OS processes. Their blocking
operations yield to other microthreads while waiting. Microthreads can also exchange
strings directly with `sendText(pid, text)` / `receiveText()`. See
`LANGUAGE_SPEC.md` section 6.

```tessera
import std.mail
import std.microthread

def main(): Int {
    val inbox = mailReceiver("orders");
    spawn([=]() -> {
        mailSend(mailSender("orders", "kitchen"), "pizza");
        return 0;
    });
    val order = mailReceive(inbox);          // "pizza"; the sender ran while main waited
    val from = mailLastSender(inbox);        // "kitchen"
    return 0;
}
```

A module enables compiler intrinsics by declaring them with
`[@Intrinsic] external def name(...)`; this is how `std.microthread` and
`std.thread` expose `spawn`/`threadStart`.

`Complex`, `Rational`, and `Quaternion` are built-in value types:
`new Complex(1.0, 2.0) * new Complex(0.0, 1.0)`, with fields `.re`/`.im`.

```tessera
import std.symbolic
import std.math.complex

def main(): Int {
    val f = sym("x^3 + 2*x");
    val df = symText(diff(f, "x"));          // "3*x^2 + 2"
    val i = imaginaryUnit();
    val minusOne = i * i;                    // -1 + 0i
    return 0;
}
```

Rings and fields (`std.math.algebra`) are values with overloaded operators:

```tessera
import std.math.algebra

def main(): Int {
    val F = primeField(7);                  // GF(7); a non-prime stops with AlgebraError
    val a = F.of(3);
    val b = a * F.of(5) + 1;                // 2 (mod 7)
    val inv = a ** -1;                      // 5 (mod 7)
    val R = integersMod(12);                // Z/12Z, a ring that is not a field
    val u = R.of(5).inverse();              // 5 (mod 12); R.of(4).inverse() is an error
    val x = F.x();
    val f = x ** 2 + x * 3 + 1;             // a polynomial in GF(7)[x]
    val r = f % (x + 1);                    // Euclidean remainder: 6
    val K = galoisField(2, 8);              // GF(256)
    val g = K.generator();
    println((g ** 7 + g + 1).inverse().toString());
    return 0;
}
```

Formulas and proofs (`std.logic`):

```tessera
import std.logic

def main(): Int {
    val p = prop("p");
    val q = prop("q");
    println(counterexample(p.implies(q)));           // p = true, q = false
    val x = intVar("x");
    println("valid: " + isValid(forAll(x, x * x >= intVal(0))));  // valid: true (asks Z3)
    val h = assume(p & q);
    val swap = impIntro(p & q, andIntro(andElim2(h), andElim1(h)));
    println(swap.toString());                         // |- p & q -> q & p
    return 0;
}
```

### String bytes

`text[i]` reads byte `i` of a String as a `Char` with a single load, which is what byte-scanning
loops need (it is vectorised at `-O3`). It is valid for `0 <= i <= text.length` and is not
bounds-checked. The bounds-safe but O(i) alternative is `text.charAt(i)`.

```tessera
import std.io

def countLines(path: String): Long {
    val mapping = mapFile(path);
    val view = mappedBytes(mapping);
    var lines: Long = 0;
    var i: Long = 0;
    while (i < mappedSize(mapping)) {
        if (view[i] == '\n') { lines = lines + 1; }
        i = i + 1;
    }
    unmapFile(mapping);
    return lines;
}
```

`examples/parallel_wc.csec` splits this loop across OS threads (`std.thread`). Build it with
`tess -O3 -march=native --emit-exe examples/parallel_wc.csec -o parallel_wc.exe`.

## Templates

Function and class templates use C++-style `template<...>` declarations with
type parameters and integer-like non-type parameters:

```ts
template<typename T>
def identity(value: T): T = value

template<typename T, Int N>
def capacity(): Int = N

template<typename T>
class Box(value: T) {
    def get(): T = value
}

def main(): Int {
    val x = identity<Int>(42);
    val n = capacity<Int, 8>();
    val box = new Box<Int>(x);
    return box.get() + n;
}
```

Template class constructor parameters are stored as fields, and class fields can
use those constructor parameters in their initializers:

```ts
template<typename T>
class Holder(initial: T) {
    var current: T = initial;
    def get(): T = current
}
```

A template class or struct may use its own instance type in its methods, which is
what operator overloading needs. Each instance is a distinct type, so mixing
instances with different arguments is a compile-time type error:

```ts
template<Int P>
struct Residue(v: Long) {
    def operator +(o: Residue<P>): Residue<P> = new Residue<P>((v + o.v) % P)
    def operator -(): Residue<P> = new Residue<P>((P - v) % P)
}

val a = new Residue<7>(3) + new Residue<7>(5);   // Residue<7>
val b = new Residue<7>(3) + new Residue<11>(3);  // error: no 'operator+' of Residue<7>
                                                 //        accepts an operand of type Residue<11>
```

`std.math.algebra` provides `Mod<N>` and `GF<P>` built this way (LANGUAGE_SPEC.md §11).

A template struct or class can be used in signatures like any type:
`def find(n: Int): Holder<Int>`. A type parameter can be bounded by interfaces; the
template arguments are checked against the bounds:

```ts
template<typename T: Show + Sized>
def label(item: T): String = item.show() + ":" + item.size()
```

## Enums And Pattern Matching

An `enum` is a type with a fixed set of variants, each optionally carrying data. Values
are built with `Enum.Variant(...)`, or with the bare variant name where it is
unambiguous, and taken apart with `match`:

```ts
enum Shape {
    Circle(radius: Double),
    Rect(w: Double, h: Double),
    Empty
}

def area(s: Shape): Double = s match {
    case Circle(r) => 3.14159 * r * r;
    case Rect(w, h) if w == h => w * w;      // a guard
    case Rect(w, h) => w * h;
    case Empty => 0.0;
}

val shapes = [Shape.Circle(1.0), Rect(2.0, 3.0), Empty];
```

After `=>`, write an expression, a single statement or a block. Use braces
for multiple statements. A line break alone does not end an arm.

```ts
def score(n: Int): Int {
    val label: String = n match {
        case 0 => return 10;
        case 1 => "ok"
        case _ => {
            println("retry");
            return 20;
        }
    };
    if (label == "ok") { return 30; }
    return 0;
}
```

Only `case 1` supplies a value for `label`. The other arms return an `Int`
from `score` and do not affect the type of the match. All arms that reach
the end of the match must produce compatible results. Inside a loop, an
arm can also use `break;` or `continue;` directly.

Patterns are `_`, literals (`0`, `-1`, `"let"`, `r"regex"`), a name (binds the value),
and variants with sub-patterns (`Some(Some(x))`, `Word("let")`); `case A | B =>`
joins patterns that bind nothing. A match on an enum must handle every variant, also
inside nested patterns: `Both(Some(_), None) is not handled` names a missing case.
Enums may be generic (`enum Tree<T> { Leaf, Node(left: Tree<T>, value: T, right: Tree<T>) }`)
and recursive, may declare methods after the variants (`def size(): Int = this match {...}`),
and get a `toString()` (`Rect(2, 3)`) used by `println` and string `+`.
Enum values are immutable and copied freely; enums without data compare with `==`.

Write `T?` for `Option<T>` in a type annotation. For example, an empty slot
can hold a struct value once equipped.

```ts
struct Item(id: Int);
struct Gear(var head: Item? = None);

def main(): Int {
    var gear = new Gear();
    gear.head = Some(new Item(42));
    gear.head = None;
    return 0;
}
```

The built-in `Option<T>` (`Some(value)`, `None`) and `Result<T, E>` (`Ok(value)`,
`Err(error)`) have `isSome`/`isNone`, `isOk`/`isErr`, `unwrap`, `unwrapOr` and
`unwrapErr`. Type arguments come from the context (`val x: Option<Int> = None`, a
parameter or return type, the payload) or are written: `Option<Int>.None`. A postfix `?`
unwraps a `Some`/`Ok` or returns the `None`/`Err` from the enclosing function:

```ts
def sum(a: String, b: String): Result<Int, String> {
    val x = parse(a)?;      // returns Err(...) from sum when parse fails
    val y = parse(b)?;
    return Ok(x + y);
}
```

## Interfaces

An interface lists methods; a class, struct or enum `implements` it. Missing methods and
different return types are compile-time errors; a method with a body is a default that
implementing types may leave out.

```ts
interface Shape {
    def area(): Double;
    def describe(): String = "area " + area()
}
class Circle(r: Double) implements Shape { def area(): Double = 3.14159 * r * r }
struct Square(s: Double) implements Shape { def area(): Double = s * s }

def total(shapes: &Array<Shape>, n: Int): Double { ... }   // dynamic dispatch
val shapes: Array<Shape> = [new Circle(1.0), new Square(2.0)];
```

A value of an implementing type is converted where the interface is expected (a declared
variable, parameter, return value, array element). Calls through an interface value
dispatch to the implementing type's method.

Generic library-shaped types such as `Vector[Int]` and `Matrix[Double]` can be
used in signatures as opaque reference types until a concrete runtime
implementation is provided.

## Control Flow

Conditional statements:

```ts
if (value > 0) {
    return 1;
} else if (value < 0) {
    return -1;
}
return 0;
```

`if` is also an expression (`val n = if (ok) { 1 } else { 0 };`). `if constexpr (...)` is
evaluated at compile time.

Loops:

```ts
for (x <- xs) {          // an array, a range (see below), a Dict or a Set
    print(x);
}

var i: Int = 0;
while (i < 5) {
    i = i + 1;
}
```

`break` leaves the innermost loop and `continue` starts its next iteration:

```ts
for (k <- 0 until 100) {
    if (k % 2 == 0) { continue; }
    if (k * k > 50) { break; }
}
```

## Collections And Ranges

Use `[n .. m]` to create an array of consecutive integers. The two `Int` bounds
are evaluated once each, left to right. Both endpoints are included when `n <= m`.
When `n > m` the array is empty. The `to` (inclusive) and `until` (exclusive)
forms only appear in a `for` header.

```ts
val xs = [1..4];
val squares = map (x <- xs) { x * x; };
val doubled = xs.map(_ * 2);
val numbers = "1,2,3".split(",").map(_.toInt);
val flat = [[1, 2], [3, 4]].flatten;
for (i <- 0 to 4)     { print(i); }   // 0,1,2,3,4
for (i <- 0 until 4)  { print(i); }   // 0,1,2,3
```

An empty literal `[]` needs an expected array type. A binding annotation or
a function's return type supplies it. The compiler rejects `val names = [];`.

```ts
def emptyInts(): Array[Int] {
    return [];
}

def main(): Int {
    val names: Array[String] = [];
    val numbers = emptyInts();
    if (names.length != 0 || numbers.length != 0) { return 1; }
    return 0;
}
```

For compiler-created arrays, `.length`, `.size` and `.count` read the element
count as a `Long`, including through an array parameter. A filtered array
reports how many elements passed the predicate. External C pointers lack
the length header.

```ts
def sum(values: &Array<Int>): Int {
    var sum = 0;
    for (v <- values) { sum = sum + v; }
    return sum;
}
```

In the native compiler, `x >>| f(a, b)` and `f(a, b) <<| x` first try
`f(x, a, b)`. If no declared function matches, the compiler can call
`x.f(a, b)`. Use the dot form to select the method explicitly.

A tuple literal supplies multiple positional arguments in order. Extra
arguments follow the tuple elements. A variable holding a tuple stays a
single argument.

```ts
def sum(x: Int, y: Int): Int = x + y
def main(): Int {
    (1, 2) >>| sum >>| println;
    return 0;
}
```

For a DataFrame, `df >>| sort("score", true) >>| head(3)` calls
`df.sort("score", true).head(3)`.

The current element in `map` and `filter` is `_`.
The filter keeps elements whose predicate is true, in their original order.

```ts
val positive = "1,-2,3" >>| split(",") >>| map(_.toInt) >>| filter(_ > 0);
val even = [1..6].filter(_ % 2 == 0);
val doubled = map(_ * 2) <<| even;
```

Mapping, filtering, and reduction syntax:

```ts
val squares = map(x <- xs) {
    x * x;
};

val even = filter(x <- xs) {
    x % 2 == 0;
};

val total = preduce(cpu, acc, x <- xs, 0) {
    acc + x;
};
```

`preduce(policy, acc, x <- xs, init)` names the accumulator. The sequential
`reduce(x <- xs, init) { ... }` names only the element.

Parallel map and policy-based reduction:

```ts
val ys = pmap(openmp, x <- xs) {
    x * x;
};

val sum = preduce(simd, acc, x <- xs, 0) {
    acc + x;
};
```

Current policy names include `cpu`, `simd`, `openmp`, and `gpu`; `pmap` may leave the
policy out (`pmap(x <- xs) { ... }`). `preduce(openmp, ...)` and `preduce(gpu, ...)` are
parsed but rejected by the type checker. `pmap(gpu, ...)` runs on the CPU.

## Dictionaries

A dictionary literal is written as in Python, `{key: value, ...}`, and has the type
`Dict<K, V>`. `K` and `V` are inferred from the entries: every key must have one type and
every value must have one type (`Int` and `Long` values widen to `Long`, integers and
floating-point values to the floating-point type, lists of one element type to `Vector[T]`).

```ts
val ages = {"alice": 30, "bob": 25};                  // Dict<String, Int>
val scores = {"math": [90, 85, 77], "art": [60, 70]}; // Dict<String, Vector[Int]>
val points = {"p": {"x": 1.5, "y": 2.0}};             // Dict<String, Dict<String, Float>>
var counts: Dict<String, Long> = {};                  // an empty dictionary needs a type

ages["carol"] = 41;         // insert or replace
ages["alice"] += 1;         // read-modify-write
val bob = ages["bob"];      // a missing key stops the program with "KeyError: 'key'"
val zed = ages.get("zed", 0);
if ("bob" in ages) { ages.remove("bob"); }
println(ages);              // {'alice': 31, 'carol': 41}

for (name <- ages) { print(name); }              // keys, in insertion order
for (name, age <- ages) { println(name + age); } // keys and values
```

Keys are `Int`, `Long`, `Char`, `Bool`, or `String` (compared by content). Values may be
any scalar, `String`, list, nested dictionary, or class instance. Methods: `size()`
(also `length()`/`count()`), `isEmpty()`, `contains(key)` (also `key in d`, `key notin d`),
`get(key)`, `get(key, default)`, `remove(key)`, `keyAt(i)`, `valueAt(i)`, `copy()`,
`clear()`, `keys()` (a `Set`), and `toString()`. Dictionaries are reference values: `val e = d`
and passing `d` to a function share the same dictionary (use `copy()` for an independent one).

## Sets

A set literal is written as in Python, `{a, b, c}`, and has the type `Set<T>`. A one-element set
needs a trailing comma, `{x,}` (`{x}` is a block whose value is `x`), and an empty set needs a type,
because `{}` alone is an empty dictionary:

```ts
val primes = {2, 3, 5, 7};              // Set<Int>
val odds = {1, 3, 5, 7, 9};
var seen: Set<String> = {};

println(primes | odds);                 // union         {2, 3, 5, 7, 1, 9}
println(primes & odds);                 // intersection  {3, 5, 7}
println(primes - odds);                 // difference    {2}
println(primes ^ odds);                 // symmetric difference {2, 1, 9}
val small = {3, 5} <= primes;           // subset (also >=, <, >, ==, !=)
if (4 notin primes) { primes.add(4); }  // add/remove return whether the set changed
for (p <- primes) { print(p); }         // insertion order
```

The keyword forms `union`, `intersect`, `diff`/`without`, `symdiff`, `subset`, `superset`,
`properSubset`, and `properSuperset` work on sets too. Elements are `Int`, `Long`, `Char`, `Bool`,
or `String`. Methods: `add`, `remove`/`discard`, `contains`, `size`, `isEmpty`, `clear`, `copy`,
`elementAt(i)`, `union`, `intersection`, `difference`, `symmetricDifference`, `isSubset`,
`isSuperset`, `isDisjoint`, `toString`.

## Tensors

Tensor types carry an element type and a shape, `Tensor<Elem, D1, D2, …>`.
A comma-separated index list reads or writes an element.

```ts
val m: Tensor<Double, 3, 3> = new Tensor<Double, 3, 3>(0.0);  // 3x3 of zeros
m[0, 0] = 2.0;                 // element write (l-value)
val trace = m[0, 0] + m[1, 1] + m[2, 2];
```

`Tensor<Elem, D1, D2, …>()` allocates a tensor on the stack.
`new Tensor<Elem, D1, D2, …>()` allocates on the heap. Either form accepts an
optional fill value and uses zero when the fill value is absent.

```ts
def example(n: Int): Float {
	val local = Tensor<Float, 2, 3>(1.0);
	var heap = new Tensor<Float, 2, n>();
	return local[1, 2] + heap[0, 0];
}
```

A stack tensor needs a local binding and a shape the compiler can determine
at compile time. Each stack tensor uses at most 64 KiB, including its
dimensions and data. You can read or write its elements and pass it to a
function that borrows it locally. A stack tensor's lifetime ends when its
function returns. To return the contents, return an owned copy such as
`clone(local)`. A stack tensor bound with `var` can be reassigned by a stack
constructor with the same shape and element type.

A top-level function can name an axis `:_name`. Each occurrence of the same
name in a signature requires the same size. Every named result axis must also
appear in a parameter.

```ts
def multiply(
	a: &Tensor<Float, :_m, :_k>,
	b: &Tensor<Float, :_k, :_n>
): Tensor<Float, :_m, :_n> = a @ b

def product(size: Int): Tensor<Float, 2, 5> {
	var m = size;
	val a = new Tensor<Float, 2, m>(1.0);
	val b = new Tensor<Float, m, 5>(2.0);
	return multiply(&a, &b);
}
```

A constructor reads an integer variable used as an axis size at allocation
time. Later assignments to the variable leave the tensor's size as allocated.
In the example, both constructors read the same value of `m`. The compiler
uses that fact to verify `:_k` and infer `Tensor<Float, 2, 5>` at the call.
A call with conflicting constant sizes fails to compile. Where both tensors
have known rank and element type but equality depends on runtime sizes, the
caller [checks the actual axes](named-runtime.md) before entering the function.
Named axes are available on direct calls to non-overloaded top-level functions.
Use [tensor shape contracts](#tensor-shape-contracts) to check how input sizes
relate to the actual result on each return path.

Whole-tensor arithmetic is component-wise, with scalar broadcast, and the
product operators bind tighter than `+`/`-`:

```ts
val a: Tensor<Int, 2, 2> = new Tensor<Int, 2, 2>(1);
val b: Tensor<Int, 2, 2> = new Tensor<Int, 2, 2>(2);
val s   = a + b;        // component-wise add
val sc  = a * 3;        // scalar broadcast
val mm  = a @ b;        // matrix multiply
val dot = a inner b;    // inner (dot) product; also `outer`, `tensor` (Kronecker)
```

Rank-1 tensors expose named components `x`/`y`/`z`/`w` (elements 0–3), so
`v.x`, `v.y = …` work alongside `v[i]`. Fortran-style sections assign a scalar
or matching tensor into a slice, e.g. `row[0:3] = 1.0`.

### Read-only tensor views

A slice read by value copies elements. In strict ownership mode, bind a
read-only view with an inferred local `val` and a borrowed slice.

```ts
def main(): Int {
    val m = new Tensor<Double, 4, 3>(1.0);
    m[2, 1] = 9.0;
    {
        val v = &m[0:4:2, 1];
        if (v[1] != 9.0) { return 1; }
        if (sum(v) != 10.0) { return 2; }
        if (innerProduct(v, v) != 82.0) { return 3; }
    }
    m[2, 1] = 5.0;
    return 0;
}
```

The view selects rows 0 and 2 of column 1, so its values are `1.0` and
`9.0`. Its sum is 10 and its inner product with itself is 1 + 81 = 82.
The program exits with status 0. The final assignment is legal because the
view goes out of scope at the closing brace of the inner block.

Here `v[1]` reads `m[2, 1]`. Each scalar index removes an axis. A slice retains
its axis with the selected length and step. The stack descriptor holds the
original data pointer, element offset, lengths and strides. Indexing checks
each bound. The source must be a local `val` initialized by a tensor constructor
with no outstanding non-view alias. Until the binding block ends, the source
is restricted to indexed reads and additional views. A view supports full
scalar indexing in its own function. Returning, capturing, mutating,
re-slicing and passing a view to user functions are rejected. Ordinary tensor
parameters retain their existing `Tensor`, `&Tensor` and `&mut Tensor` modes.

In a free function, the LLVM backend also accepts `sum(v)` and
`innerProduct(v, w)` on local rank-one `Double` views. The builtins read
in increasing logical index order. As for dense tensors, the inner product
stops at the shorter length. An empty reduction yields zero. Creation checks
the reachable storage interval once. The loop condition then guards all
element reads. See [view reductions](../tests/positive/11_tensor/133_view_reduction.csec).

For benchmarks, set `TESS_VIEW_PLAN` to `fused` or `material` when emitting
IR to force direct accumulation or a temporary product vector. The default
kernel chooses at runtime from the lengths and strides. Empty inputs and
failed temporary allocations use direct accumulation.

`addAxis(matrix, bias, axis)` adds a vector to a matrix of the same element
type. For shape `[B, H]`, literal `0` selects `bias[i]` of length B and literal
`1` selects `bias[j]` of length H at output position `[i, j]`. The result has
shape `[B, H]`. The loop reads the vector directly. Known size conflicts are
compile errors and runtime sizes are checked before allocation.

See [views](../tests/positive/11_tensor/130_tensor_view.csec) and
[axis selection](../tests/positive/11_tensor/131_add_axis.csec).
The [CMake selfhost targets](../selfhost/README.md) share the native compiler passes.
The independent bootstrap compiler rejects borrowed slices, `addAxis`, named axes,
visibility modifiers and derives.

On Windows with LLVM 23, use JIT `--run`, `--run-ir` or a linked executable.
The legacy LLVM interpreter fallback, selected when no JIT target is
available, ran the integer module example. It failed explicitly resolving
`malloc` for the heap tensor examples and loading the aggregate in the
[generated validator](reflection.md). Those examples are unsupported on
that fallback.

```ts
// One layer of a feed-forward network: h = ReLU(x @ W + b)
def layer(x: Tensor<Double, 1, 3>, w: Tensor<Double, 3, 4>,
          b: Tensor<Double, 1, 4>): Tensor<Double, 1, 4> {
    return (x @ w) + b;   // then apply an activation element-wise
}
```

A complete two-layer network is in
[examples/feedforward_nn.csec](../examples/feedforward_nn.csec).

Reductions and helpers (`axis` is a constant; a negative one counts from the last):

```ts
val cols = sum(m, 0);          // Tensor<Double, 3> for a Tensor<Double, 2, 3>; also mean, max, min, prod
val top = max(m);              // all elements (also min, prod; sum and mean as before)
val at = argmax(m);            // flat row-major index (also argmin)
val z = zerosLike(m);          // also onesLike(m), fullLike(m, 2.5)
fillUniform(noise, 0.0, 1.0);  // in place; fillNormal(t, mean, sd); an optional 4th argument is an Rng handle
```

Elements are stored as doubles; elements of `Tensor<Int, …>`, `Tensor<Long, …>` and
`Tensor<Float, …>` read as values of that type and are converted when stored.

## Math And Set Helpers

Scalar math helpers include:

```ts
abs(x);
sign(x);
floor(x);
ceil(x);
round(x);
lcm(a, b);
clamp(x, low, high);
between(x, low, high);
approxEq(a, b, eps);
```

`f'(x)` and `f''(x)` evaluate the first and second derivative of a one-argument function `f`
numerically.

Set helpers include:

```ts
emptySet();
singleton(x);
cardinality(s);
disjoint(a, b);
complement(a, universe);
```

## Native Dynamic Library Calls

Runtime dynamic loading uses handles and symbol pointers represented as `Long`:

```ts
[@DllImport("libm.so", "cos")]
external def nativeCos(value: Double): Double;

def main(): Int {
    val imported: Double = nativeCos(0.0);

    val handle: Long = loadLibrary("libm.so.6");
    val symbol: Long = getSymbol(handle, "cos");
    val value: Double = callNativeDouble1(symbol, 0.0);
    closeLibrary(handle);
    return 0;
}
```

Integer-like calls use `callNative0`, `callNative1`, `callNative2`, and
`callNative3`. Floating-point calls use `callNativeDouble0`,
`callNativeDouble1`, and `callNativeDouble2`.

The local name `nativeCos` is intentionally different from the imported C symbol
`"cos"`. A Tessera call named `cos(...)` is already a built-in scalar math
call, so use a different local name when importing the C library symbol directly.

## Process Arguments

The native compiler passes arguments to `main` in order, excluding the
executable name. With no arguments, `args.length` is zero.

```ts
def main(args: Array[String]): Int {
    for (arg <- args) { println(arg); }
    return 0;
}
```

Save this as `app.t`. Running `tess --run app.t -- first "two words"`
prints `first` and `two words` on separate lines.

The runtime functions use a different index convention. `commandLineArg(0)`
is the executable path when available, so `commandLineArg(1)` corresponds
to `args[0]` when a first argument exists. `commandLineArgCount()` returns
an `Int`. Out-of-range calls to `commandLineArg` return an empty string.

## LaTeX-Inspired Math

The parser includes experimental inline and block LaTeX-inspired math forms for
matrix, summation, product, set, and function-style notation. See the fixtures in
`tests/positive/07_math_latex` for currently supported examples.

Every name a formula uses must be declared, like any other variable. A declaration can spell the
name the way the formula writes it, between `$` signs:

```csec
val $\alpha$ = 0.5e0;
val $x_1$ = 3.0e0;
val $\mathcal{F}$ = 2.0e0;
val y = $\alpha \cdot x_1 + \mathcal{F}$;
```

Mathematical constants come from `std.math.constants`: `\pi`, `\e`, `\phi` (golden ratio),
`\gamma` (Euler-Mascheroni), `\tau`, `\infty` and `\i` (the imaginary unit, a `Complex`).

```csec
import std.math.constants
val area = $\pi \cdot r^2$;
```

`\sum` and `\prod` bind their index (`\sum_{k=1}^{n} k^2`), `\int_{t=a}^{b}` integrates numerically
over `t` (`x` when the lower limit names no variable), and `\lim_{x=a}` evaluates the limit
numerically on both sides of `a`. The body of each is the product term that follows it. Other large
operators (`\oint`, `\bigcup`, `\liminf`, ...) are rejected for now.

Use one `\forall` to run several indexed assignments in order at each index.
Here `y[i]` uses the updated value of `x[i]`.

```csec
$\forall_{i<n}{
    x[i] = x[i] + 1.0;
    y[i] = x[i] * 2.0
}$;
```

Use `val` for a value local to one iteration. A guard applies only to the
following assignment. When false, it skips the target and the right-hand side.
This example sums each row locally and writes only positive totals.

```csec
$\forall_{i<m}{
    val total = \sum_{j=0}^{n-1} a[i,j];
    if (total > 0.0) y[i] = total
}$;
```

Keep separate loops when a later operation needs the entire previous pass to
finish. For example, [the DFT](../examples/fft_denoise.csec) computes all
frequency bins before copying the results over its input.

The native compiler can fuse adjacent pointwise `\forall` statements. For example,
these three statements generate one loop:

```csec
val x = new Tensor<Double, 8>(0.0);
val y = new Tensor<Double, 8>(0.0);
$\forall_{i<8}{x[i] = x[i] + 2.0}$;
$\forall_{i<8}{y[i] = x[i] * 3.0}$;
$\forall_{i<8}{x[i] = y[i] + 1.0}$;
```

Fusion requires matching axis names and bounds (integer literals or the same
identifier). Each tensor must be a local `val` created with `new Tensor<Double, ...>`
in the same block. Each access must use all loop indices in order, such as
`a[i,j]`. The compiler accepts numeric literals and built-in addition, subtraction
and multiplication. Local bindings, guards, calls, slices, shifted indices and transposes keep separate
loops. Ordinary `for` statements are unaffected.

## Syntax Sugar

These forms are shorthand for code you could write with the constructs above. The direct compiler
(`tess`) accepts them; the self-hosted compiler does not.

Comparison chains. `a < b <= c` means `a < b and b <= c`, and `b` is evaluated once. A chain uses
only `<`/`<=` or only `>`/`>=`. `<`, `<=`, `>`, `>=` are not defined for `Bool`, so `0 <= i < n`
cannot be read as `(0 <= i) < n`.

```ts
requires 0 <= i < n
```

Pattern tests. `e is P` is `true` when `e` matches the pattern `P`. In an `if` condition the names
the pattern binds can be used in the conditions joined to its right with `and` and in the `then`
block:

```ts
if (shape is Rect(w, h) and w == h) { return "square"; }
val n = if (opt is Some(x)) { x } else { 0 };
```

Binding or leaving. `val P = e else { ... }` binds the names in `P` for the rest of the block when
`e` matches; otherwise the `else` block runs and must end with `return`, `break` or `continue`:

```ts
val Some(config) = load(path) else { return Err("no config"); };
```

Fallback. `e ?? d` is the payload of a `Some`/`Ok` value `e`, or `d` for `None`/`Err`. `d` is
evaluated only when it is needed, and `??` groups to the right: `a ?? b ?? 0`.

Short lambdas. `(x: Int) -> x + 1` and `(a, b) -> { ... }` are lambdas that capture by value, like
`[=]`. Assigning a captured variable in one is an error, because only the copy would change; write
`[&](...) -> { ... }` for that. The bracket form lists its captures (`[=]`, `[&]`, `[a, b]`), may
leave parameter types out, and always has a block body.

Compound assignment. Besides `+= -= *= /= %=` there are `**=`, `<<=`, `>>=`, `&=`, `|=` and `^=`.

String interpolation. `"${expr}"` embeds any expression, and `"${expr:spec}"` formats it. The spec is
`[[fill]align][sign][width][.precision][type]`: align `<`, `>` or `^`; sign `+` or a space; a width
starting with `0` pads numbers with zeros; type `d x X o b` for integers, `f F e E g G %` for
floating point and `s` for strings, where a precision truncates. `"\${"` is a literal `${`.

```ts
"${pi:.3f}"        // 3.142
"[${42:05d}]"      // [00042]
"${255:x}"         // ff
"[${"ab":*^8}]"    // [***ab***]
"${ratio:.1%}"     // 25.6%
```

Struct copies. `p.copy(y = 5)` returns a copy of the struct value `p` with the named fields replaced.
Every struct gets `copy` unless it declares its own. The receiver must be a named value.

## Macros

A macro rewrites code before it is compiled. A declarative macro lists patterns and what each
expands to:

```ts
macro square {
    ($x:expr) => { $x * $x };
}

macro swap {
    ($a:ident, $b:ident) => { val t = $a; $a = $b; $b = t; };
}

macro sum {
    () => { 0 };
    ($x:expr $(, $rest:expr)*) => { $x + sum!($($rest),*) };
}

def main(): Int {
    var t = 1;
    var u = 2;
    swap!(t, u);                 // the macro's own `t` does not clash with this one
    return square!(t + 1) + sum!(1, 2, 3);   // 9 + 6
}
```

`$x:expr` matches an expression; the other kinds are `ident`, `ty`, `pat`, `stmt`, `block`, `item`,
`literal` and `tt` (one token or a bracketed group). `$( ... ),*` repeats. Names a macro body
introduces stay private to the expansion, and names it uses refer to top-level declarations, not to
the caller's locals. `tess --expand app.t` prints the program after expansion.

Procedural macros are Tessera functions over token streams, kept in their own module:

```ts
// mymacros.t
import std.macro;

[@Macro]
def count(input: TokenStream): TokenStream = tokens().int(input.parts(","))

[@DeriveMacro("Named")]
def deriveNamed(item: TokenStream): TokenStream {
    val name = item.slice(1, 2);
    return tokens().code("def ident_concat!(").append(name).code(", Name)(): String = ").str(name.text(0));
}
```

```ts
// app.t
import macro mymacros;

[@Derive(Named)]
struct Point(x: Int, y: Int) {}

def main(): Int = count!(a, b, c)     // 3; PointName() == "Point"
```

### Typed expression macros

A typed macro sees the types of its arguments before it selects a result.
The first matching `yield` supplies one expression. At runtime, the program evaluates
the original arguments once each, in source order, even if the selected
expression ignores an argument or uses it more than once.

```ts
typed macro knownValue(x): Int {
    when known(x) yield value(x);
    yield -1;
}

constexpr def square(n: Int): Int = n * n

def nextValue(): Int {
    println(99);
    return 3;
}

def main(): Int {
    println(knownValue!(constexpr(square(5))));
    println(knownValue!(nextValue()));
    return 0;
}
```

The first call sees the compile-time value `25`. The second sees a runtime
`Int` and selects `-1`. The argument still runs once before the fallback
result is printed. The output is

```text
25
99
-1
```

#### Inferring the input from the result

This macro forwards its input and lets the surrounding declaration
supply the missing element type.

```ts
typed macro pass(x) { yield x; }

def main(): Int {
    val values: Array[Int] = pass!(pass!([]));
    return 0;
}
```

Removing the annotation leaves both the input and the result unresolved.
The compiler reports `TM_INFERENCE_CYCLE`. A validator can use
`require type(x) == Int;` or compare static axes with `dim(x, 1)`.
Axes start at zero. See the [macro grammar](grammar.md#21-macros) and
[typed macro rules](../LANGUAGE_SPEC.md#204-typed-expression-macros).

## Notes

- Statements generally end with `;`.
- Blocks use `{ ... }`.
- Ownership is strict by default. Compile with `--no-strict-ownership` to fall
  back to box-only move-checking for code that has not been migrated;
  `--strict-ownership` forces it on explicitly.
- For the full ownership/borrow/move/destruction model and its milestone status
  see [memory-model-design.md](memory-model-design.md); runnable examples are in
  `examples/strict_ownership_demo.csec` and
  `examples/strict_ownership_errors.csec`.
- The language and runtime are evolving; tests under `tests/positive`,
  `tests/semantic_positive`, `tests/negative`, and `tests/native` are the best
  reference for exact accepted syntax.
