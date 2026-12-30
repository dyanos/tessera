# Tessera Language Specification — Concurrency and Standard Library

The native driver and the CMake `tess-selfhost` targets use the same language
implementation. Restrictions on the self-hosted compiler in this document
refer to the independent bootstrap built from `selfhost/src/compiler.csec`.
See [grammar](docs/grammar.md), [syntax](docs/syntax.md), and the
[grammar test index](docs/grammar-coverage.md).

## 1. Library imports and intrinsics

### 1.1 Import resolution

```
import a.b.c
import "relative/path.t"
```

`import` textually includes a source file once (cycles and repeats are ignored). A
target is resolved in this order; the first existing file wins:

1. relative to the importing file, then the working directory (`a.b.c` as given, then
   as `a/b/c.t`);
2. the **standard-library roots**, as `<root>/a/b/c.t`:
   1. directories passed with `--lib-path <dir>` (native compiler);
   2. entries of the `TESS_LIB_PATH` environment variable, then of the older
      `CSEC_LIB_PATH` (`;`-separated on Windows, `:` elsewhere);
   3. `lib/` next to the runtime library (`System.Native.dll`), and `lib/` in up to two
      parent directories of it (so a build in `x64/Debug` finds the repository `lib/`).

A target without an extension names a `.t` file; where no `.t` file exists, the `.csec`
file of the same name is used. An import that resolves to no file is left in place and
ignored, as before.

A first line that starts with `#!` is ignored, so a source file can carry a shebang line
(`#!/usr/bin/env -S tess --run`).

**Program entry.** The native compiler accepts `def main(): Int` and
`def main(args: Array[String]): Int`. The array contains the command-line arguments
in order, excluding the executable name. It is empty when no arguments are supplied.
With `tess --run main.t -- first "two words"`, the following program prints
`first` and `two words` on separate lines and exits with status 0.

```
def main(args: Array[String]): Int {
    for (arg <- args) { println(arg); }
    return 0;
}
```

**File-scoped functions.** A top-level `public def f` exposes `alias.f` to importing files.
A `private def f` is local to its file. Both use unqualified calls within that file.
The following legacy alias rules apply to unmarked functions. See [module API](docs/module-api.md).

**Aliases.** `import a.b.c = name;` (also `import "path.t" = name;`) imports the module as
usual and also gives it a local name:

```
import std.dataframe = df;

def main(): Int {
    val t = df.readParquet("sales.parquet");   // same as readParquet(...)
    return 0;
}
```

- In the importing file, `name.f` refers to `f` when `f` is a top-level function (`def` or
  `external def`, intrinsics included) of the aliased module. The module's names also stay
  available unqualified, since imports are textual.
- `name.x`, where `x` is not a function of the module, is left alone. So a variable that shares
  the alias name keeps its members (`val df = "abc"; df.length`).
- Aliases are per file. They are not applied inside comments or string literals, and they do
  not reach the files that the module itself imports.
- It is an error to alias a module that cannot be found, to use one alias for two modules, or
  to use an alias that is not an identifier.

Both compilers share one implementation of this lookup (`csecFindLibraryModule` in
`src/native_runtime/runtime_services.inc`).

### 1.2 Intrinsics

The compiler has built-in lowerings for some operations that cannot be written in the
language itself (they take closures, or need code generation). They are **off by
default**. A library module enables one by declaring it with the `Intrinsic` attribute:

```
[@Intrinsic] external def spawn(body: () => Int): Int;
```

The declaration emits no code; it only makes the name available, with the compiler's
built-in meaning, to the program that imports the module. So the compiler author
decides, module by module, which intrinsics an `import` exposes. Calling an intrinsic
name that no imported module declared is an ordinary unresolved call (an error).

| Intrinsic | Declared by |
| --- | --- |
| `spawn self send receive receiveTimeout yield isAlive monitor mailboxSize processCount joinProcesses` | `std.microthread` |
| `threadStart` | `std.thread` |

### 1.3 Standard library modules (`lib/std`)

| Module | Contents |
| --- | --- |
| `std.microthread` | Erlang-style processes (§2) |
| `std.thread` | OS threads, mutexes, atomics, channels |
| `std.dataframe` | Polars-style DataFrame / LazyFrame / expressions; Parquet, CSV, and .npy (§8) |
| `std.process` | running OS processes (`runCommand`, `commandOutput`, `startProcess`, `waitProcess`, ...) |
| `std.math.natural` | `Nat` division/modulo/power/gcd/lcm/isqrt, primality, factorial, binomial, Fibonacci |
| `std.math.real` | constants and real-number helpers |
| `std.math.complex` | complex numbers: `imaginaryUnit()`, `conj`, `cabs`, `carg`, `cexp`, `clog`, `csqrt`, `cpow`, ... |
| `std.math.algebra` | rings and fields with operator overloading: Z/nZ, GF(p), GF(p)[x], GF(p^k) (§11) |
| `std.logic` | formulas, validity / counterexamples with Z3, and an LCF-style proof kernel (§13) |
| `std.random` | xoshiro256** random numbers: shared and seeded generators, uniform/integer/normal (§17.2) |
| `std.autodiff` | forward-mode automatic differentiation with dual numbers (§17.3) |
| `std.symbolic` | symbolic algebra: parse, simplify, expand, diff, integrate, subst, solve, evaluate, print |
| `std.pipe` | byte/line pipes between threads and microthreads; child processes with piped stdin/stdout (§6) |
| `std.shared` | shared memory: private (threads/microthreads) or named (across OS processes) (§6) |
| `std.mail` | named mailboxes with mail senders and receivers, across threads, microthreads, and processes (§6) |
| `std.io` | `File`, chunked reads, memory-mapped files, `parseInt`/`parseLong` (§7) |
| `std.json` | JSON documents: parse, path queries, build, print (§9) |
| `std.net` | plain TCP sockets (§9) |
| `std.http` | HTTP(S) client, streamed bodies and Server-Sent Events, URL and HTML helpers (§9) |
| `std.openai` | client for OpenAI-compatible APIs: chat, streaming, tool calls, embeddings, models (§9) |

### 1.4 Unicode identifiers

Identifiers may contain non-ASCII code points in valid UTF-8 source except
the operator ranges U+2200–U+22FF and U+2A00–U+2AFF,
including Korean, Japanese, and Chinese characters. A Unicode character may start
an identifier or appear after its first character; ASCII letters, digits, and `_`
follow the usual identifier rules. The same rule applies to variable and parameter
names, functions, classes, structs, enums and their variants, object names, fields,
properties, methods, and import aliases. Reserved ASCII keywords keep their existing
meaning.

The native and CMake selfhost drivers support these identifiers. The independent bootstrap's UTF-8
identifier handling and LLVM emission are not yet equivalent; in particular, it can
emit invalid LLVM for non-ASCII function names.

```csec
class 원(반지름: Int) {
    def 지름(): Int = 반지름 * 2
}

def 합계(값: Int): Int = 값 + 1

def main(): Int {
    val 도형 = new 원(4);
    val 결과 = 합계(도형.지름());
    return 결과;
}
```

## 2. Microthreads (`import std.microthread`)

A *process* is a lightweight user-mode thread with its own stack and a private FIFO
mailbox of `Int` messages. Processes share nothing.

```
val pid = spawn([=]() -> { val n = receive(); send(parent, n * 2); return 0; });
```

- `spawn(f)`: `f` must be a zero-parameter lambda **literal** capturing by value (`[=]`
  or an explicit capture list), or the name of a zero-parameter function. `[&]`
  lambdas, lambdas with parameters, and closure-valued variables are compile errors.
  The lambda's captured values are copied into the new process at spawn time.
- Scheduling is cooperative and M:1 per OS thread. Processes run in FIFO order and
  switch only at `receive`/`receiveTimeout` with an empty mailbox, `await` of an
  unfinished future, `yield`, `joinProcesses`, and process exit.
- `main` is pid 1. When `main` returns the program ends; `joinProcesses()` first runs
  the other processes until none can make progress.
- If every process is blocked in `receive`/`await` and no timeout is pending, the
  runtime prints a deadlock diagnostic and exits with status 70.
- Besides `Int` messages each process has a FIFO mailbox of strings:
  `sendText(pid, text)`, `receiveText()`, `receiveTextTimeout(ms, fallback)`,
  `textMailboxSize()`. The text is copied to the receiver.

## 3. Asynchronous execution: `go`, `async`, `await`

```
PrefixExpression ::= 'go' CallExpression
                   | 'async' CallExpression
                   | 'await' PrefixExpression
```

`go` is a reserved keyword. `async` keeps its meaning as a declaration modifier when it
is directly followed by `def` (or `unsafe def`); anywhere else it starts an `async`
expression.

- `go f(a, b)` evaluates the arguments in the caller, starts the call in a new
  microthread, discards its result, and yields the new process id (`Int`).
- `async f(a, b)` does the same but yields a `Future<T>`, where `T` is the call's type.
- `await e`:
  - if `e : Future<T>`, blocks the current microthread until the task has finished and
    yields its `T` result. Scalars and shared values can be awaited repeatedly.
    An owned result transfers to the caller on the first await, and further awaits fail;
  - otherwise `e` must appear inside an `async def`, and the value is yielded unchanged
    (an `async def` still runs synchronously when called directly).
- The operand of `go`/`async` must be a call of a named function. Arguments may not be
  borrows (`&x`, `&mut x`): the task can outlive them.
- `await` keeps the ownership rule that no borrow may be live across it.
- Supported result types for `Future<T>`: integers, `Boolean`, `Double`, `Float`,
  `String`, and other pointer-represented values.
- `go`/`async`/`await` need no import; they use the same runtime scheduler as
  `std.microthread`.

## 4. Built-in number aggregates

`Complex { re: Double, im: Double }`, `Rational { numerator: Long, denominator: Long }`
and `Quaternion { w, x, y, z: Double }` are built-in **value** types (copied like
`struct`s; no `<-` needed):

- construction: `new Complex(re, im)`, `new Rational(n, d)`, `new Quaternion(w, x, y, z)`;
- fields are read with `.re`, `.im`, etc. on any expression (`conj(z).im`);
- `+ - * /` between two values of the same type (no `/` for `Quaternion`).

## 5. Fixed-width integers and booleans

For each width N in 8, 16, 32, 64, 128, 256, 512 and 1024, Tessera provides
two integer types. The signed type `iN` ranges from -2^(N-1) through 2^(N-1) - 1.
The unsigned type `uiN` ranges from 0 through 2^N - 1. The lowercase name
`bool` is an alias for `Bool` and accepts `true` and `false`.

An integer literal must fit its expected type. For example, `val a: i8 = -128`
and `val b: ui8 = 255` are valid. The compiler rejects `val c: ui8 = 256`.
For operands of the same type, addition, subtraction and multiplication wrap
modulo 2^N. Comparisons, division, remainder and right shift use the signedness
of the type. To mix integer types, convert explicitly with a target type such
as `ui128(x)`, `Int(x)` or `Long(x)`. Widening extends the source sign bit for
signed integers and uses zeros for unsigned integers. Narrowing retains the
low bits. A literal passed directly to a fixed-width constructor must fit.

```tessera
def increment(x: ui8): ui8 = x + 1;
def negative(x: i128): bool = x < 0;
```

## 6. Communication between threads, microthreads, and processes

| Mechanism | Module | Threads | Microthreads | OS processes |
| --- | --- | --- | --- | --- |
| Int / text messages | `std.microthread` | — (one scheduler per thread) | yes | — |
| Channels (Long) | `std.thread` | yes | yes | — |
| Pipes | `std.pipe` | yes | yes | child stdin/stdout (`pipeOpenProcess`) |
| Shared memory | `std.shared` | yes | yes | named regions (`sharedOpen`) |
| Mail | `std.mail` | yes | yes | yes (named mailboxes) |

**Cooperative blocking.** Every blocking operation of `std.pipe`, `std.shared`
(`sharedLock`), `std.mail`, and `std.thread` (`mutexLock`, `channelReceive`,
`channelReceiveTimeout`, `threadJoin`) yields to the other runnable microthreads of its
OS thread while it waits, and sleeps when there are none. So a microthread waiting
on a pipe or for mail never stalls the rest of its thread, and microthread stages can be
chained into a pipeline with pipes.

**Pipes.** `pipeNew()` creates an in-process byte pipe. `pipeWrite`/`pipeWriteLine`
append; `pipeRead(max)`/`pipeReadLine()` wait for data; `pipeClose` ends the input, after
which readers drain what remains and then see end of input (`pipeAtEnd`).
`pipeOpenProcess(command)` starts a shell command whose stdin and stdout are connected to
the caller: `processWrite[Line]`, `processCloseInput`, `processReadLine`,
`processReadAll`, `processFinish` (waits; returns the exit code).

**Shared memory.** `sharedNew(bytes)` is private to the program; `sharedOpen(name,
bytes)` names a region shared by every process of the user session that opens the name.
The first opener creates it zero-filled. Memory is addressed as `Long`/`Double` slots
(`index * 8` bytes), bytes, or NUL-terminated strings at a byte offset. Out-of-range
accesses read 0 and are ignored. `sharedAddLong` and `sharedCompareExchange` are atomic.
`sharedLock`/`sharedUnlock` is a region-wide lock that also works across processes.

**Mail.** A mailbox is identified by name. `mailSender(mailbox, senderName)` and
`mailReceiver(mailbox)` open endpoints, from any thread, microthread, or process.
`mailSend[Tagged]` queues a string (with an optional `Long` tag). `mailReceive`,
`mailReceiveTimeout`, and `mailPoll` take the oldest message. `mailLastSender` and
`mailLastTag` describe the message last received through that endpoint. Messages are
copied and delivered FIFO. A mailbox holds about 1 MiB of queued mail, and a send to a
full mailbox returns `false`.

**Threads, mutexes, and channels.** `threadStart(body)` runs `body` on a new OS thread and
`threadJoin` returns its result. A thread that is never joined is abandoned when `main`
returns, and the program still exits normally. Mutexes are not recursive. Microthreads may
contend for one, and `mutexUnlock` on a mutex that is not locked returns `false`.
Channels are unbounded FIFO queues of `Long`. `channelSend` returns `false` once the channel is
closed. `channelReceive(ch, fallback)` returns `fallback` when the channel is closed and empty,
and `channelReceiveTimeout(ch, ms, fallback)` also returns it after `ms` milliseconds with no
value. `channelClosed` reports whether the channel is closed, and `channelFree` closes it and
releases the handle.

## 7. String bytes and file input

**`text[i]`.** Indexing a `String` with one integer (`Int` or `Long`) yields byte `i` as a `Char`.
It compiles to a single load, with no call and no scan, so byte loops optimise like C loops (and
are vectorised at `-O2`/`-O3`). Valid indices are `0 <= i <= text.length`, where index
`text.length` is the terminating NUL. As with C strings, other indices are out of bounds and are not
checked. Slices of strings are not supported. (`text.charAt(i)` remains available; it is bounds
safe but scans from the start, i.e. O(i).)

**String helpers.** `text.split(separator)` returns an `Array<String>` and keeps empty fields,
including trailing ones. For example, `"a::b::".split("::")` yields `["a", "b", ""]`.
`text.replace(from, to)` replaces all non-overlapping matches from left to right.
Both operations use literal strings. An empty separator gives a single field containing the
original text, and an empty search string leaves the text unchanged. `text.isBlank()` checks
for empty text or only whitespace as classified by the C runtime.

**Byte conversions.** `Int(ch)` converts a `Char` to an unsigned byte value from 0 through 255.
`Char(code)` keeps the low eight bits of an `Int`. For example, `Int('A')` is 65 and
`Int(Char(-1))` is 255. Both conversions are explicit.

**`std.console`.** After `import std.console`, `pollKey(): Char?` returns immediately with
`Some(ch)` for one available character or `None` when no input is ready, at EOF or on error.
Windows console input skips key events without a character in the range 1 through 255.
POSIX terminals and redirected input return individual bytes. Use a single input reader.

**`std.io`.**
- `openFile(path, mode = "r")` returns a `File`. Check `isOpen()` before use and call `close()`
  when done. Modes are `r` (read), `w` (create or truncate) and `a` (append), optionally followed
  by `b`. All modes use binary offsets. `fileExist(path)` tests whether the file size is available.
- `readLine()` removes LF or CRLF and returns `""` at EOF. Check `atEnd()` before reading to
  distinguish EOF from a blank line. `readLines()` returns the remaining lines as `Array<String>`.
  A final line terminator adds no extra line.
- `readText()` and `readBytes()` read the remaining bytes into a managed `String`.
  `readBytes(n)` reads up to n bytes. Use `lastReadCount()` and indexing for embedded NULs.
  The count includes consumed line endings. Use `seek(offset)` to reposition from the start.
- `write(text)` and `writeLine(text)` return the number of bytes written or -1 for an invalid
  writer. `writeLine` appends LF. `flush()` reports whether buffered output was flushed.
- `openRead(path)`, `seekTo(file, offset)`, `readChunk(file, maxBytes)`, and `lastReadCount(file)`
  read a file in binary mode in chunks. The byte count is reported separately, so data containing
  NUL bytes is exact. Each chunk is a fresh allocation; free it with `releaseChunk`.
- `mapFile(path)` maps a whole file read-only. `mappedBytes(m)` is a view for `view[i]`,
  `0 <= i < mappedSize(m)` (use a `Long` index beyond 2 GiB). It is not NUL-terminated and stays
  valid until `unmapFile(m)`. One mapping can be scanned by several threads.
- `fileSize(path)`, `parseInt(text, fallback)`, `parseLong(text, fallback)`.

**Target.** The native compiler gives every module the host's target triple and data layout before
code generation. The default CPU is the portable baseline (SSE2 on x86-64); `-march=native` targets
the build machine's CPU (e.g. AVX2/AVX-512).

`examples/parallel_wc.csec` is a parallel `wc -l` built from these pieces.

## 8. Data frames and Parquet (`import std.dataframe`)

`std.dataframe` is modelled on [Polars](https://pola.rs): eager `DataFrame`s, lazy `LazyFrame`
queries, and composable expressions. Columns have the dtypes `i64`, `f64`, `str`, and `bool`, and
any cell may be null.

```csec
import std.dataframe = pl;

def main(): Int {
    val sales = pl.readParquet("sales.parquet");
    val top = sales
        .filter((pl.col("amount") > 100) & pl.col("region").isNotNull())
        .withColumns((pl.col("qty") * pl.col("price")).alias("total"))
        .groupBy("region")
        .agg(pl.col("total").sum(), pl.col("amount").mean().alias("avg"), pl.len())
        .sort("total", true);
    println(top.toString());

    // Lazy: optimized, then run by collect().
    val q = pl.scanParquet("sales.parquet")
        .filter(pl.col("region") == "east")
        .select(pl.col("amount"), pl.col("qty"))
        .head(10);
    println(q.explain());
    val firstTen = q.collect();
    return 0;
}
```

**Expressions** (`Expr`). They are built with `col(name)`, `all()`, `lit(value)`, `len()`, and
`when(cond).then(a).otherwise(b)`.
- Arithmetic is `+ - * / %`. `/` always gives `f64`, `%` follows the divisor's sign, and `+` on two
  strings concatenates them.
- Comparisons are `== != < <= > >=`. A comparison operand may be another expression or a
  `Long`, `Double`, `String`, or `Boolean`.
- Logic is `&`, `|`, `.and()`, `.or()`, `.not()`, with Kleene nulls (false & null = false, true | null = true).
- Null handling is `isNull`, `isNotNull`, and `fillNull`.
- Math functions are `abs`, `sqrt`, `exp`, `log`, `floor`, `ceil`, `round(n)`, and `neg`.
- Other functions are `cast("i64" | "f64" | "str" | "bool")`, `isBetween(lo, hi)`, and `alias(name)`.
- String functions go through `.str()`: `contains`, `startsWith`, and `endsWith` (all literal
  matches), `lenChars`, `lenBytes`, `toUppercase`, `toLowercase`, `stripChars`, `replace`, and
  `replaceAll`.
- Aggregations are `sum`, `mean`, `min`, `max`, `count` (non-null cells), `std`, `var` (ddof 1),
  `median`, `first`, `last`, `nUnique`, and `nullCount`. In a select an aggregation is a scalar that
  broadcasts; inside `agg()` it is computed per group. `expr.over("k")` computes it per group of `k`
  and keeps one value per row (a window function).
- An output column is named after the expression's leftmost input column (`literal` for a literal,
  `len` for `len()`), or after its `alias`.

**DataFrame.**
- Shape: `height`, `width`, `shape`, `columnName(i)`, `dtype(name)`, and `schema`.
- Columns: `select(...)` (expressions, or `"a,b"`), `withColumns(...)`, `withColumn`, `drop`,
  `rename("old=new,...")`, and `withRowIndex`.
- Rows: `filter`, `head`, `tail`, `slice`, `limit`, `unique([subset])`, and `dropNulls([subset])`.
- `sort(by[, descending[, nullsLast]])` sorts by `"a,-b"` or by an expression. The sort is stable,
  and nulls come first by default, as in Polars.
- `groupBy(keys).agg(...)` (or `.len()`) keeps the groups in order of first appearance.
- `join(other, on[, how[, suffix]])` takes `on` as `"k"`, `"a,b"`, or `"l=r"`. `how` is `inner`,
  `left`, `full`, `semi`, `anti`, or `cross`.
- Summaries: `vstack`, `describe`, `nullCount`, `sum`, `mean`, `min`, `max`, `std`, and `median`.
- Cells: `getLong`, `getDouble`, `getString`, `isNull`, and `itemLong`/`itemDouble`/`itemString`.
- Output: `toString([maxRows])` gives a Polars-style table (UTF-8 box drawing, or ASCII through
  `setTableFormat("ascii")`; on a Windows console that is not in UTF-8 mode the default is ASCII).
  `writeParquet`, `writeCsv`, and `toCsv` write the frame out.
- `lazy()` turns the frame into a `LazyFrame`.

**LazyFrame.**
- Building: `scanParquet(path)`, `scanCsv(path)`, or `df.lazy()`, then the same operations as a
  DataFrame. `collect()` runs the query, `explain()` shows the optimized plan (`explain(false)`
  the plan as written), and `columns()` lists the output columns.
- Predicate pushdown: filters move below sorts, `withColumns` (when they do not read the new
  columns), group keys, and the left side of joins, down into the scan. At the scan, Parquet
  row-group min/max statistics skip row groups the filter cannot match.
- Projection pushdown: a scan reads only the columns the query uses, and unused `withColumns`
  outputs are dropped.
- Limit pushdown: `head(n)` over a scan stops reading row groups once it has `n` rows.
- `lastScanInfo()` reports what the last scan read (`row_groups=1/3 columns=2/6`).

**Input and output.** `readParquet(path[, "a,b"])`, `readCsv(path)`, `readCsvString(text)`,
`readNpy(path)`, `scanParquet`, `scanCsv`, and `concat(a, b)`.
- Parquet: the reader handles flat schemas, data pages v1 and v2, and the PLAIN, dictionary, RLE,
  DELTA_*, and BYTE_STREAM_SPLIT encodings.
- Compression: UNCOMPRESSED, SNAPPY, GZIP, and LZ4_RAW are built in. ZSTD, which Polars writes by
  default, needs a runtime built with libzstd (`dfZstdSupported()`; CMake `CSEC_WITH_ZSTD`, AUTO
  by default).
- Types: booleans become `bool`; integers, DATE (days), TIMESTAMP (the file's unit), and INT96
  (nanoseconds) become `i64`; floats and DECIMAL become `f64`; byte arrays become `str`. Nested and
  repeated columns are rejected; read the flat ones by name.
- Parallelism: columns are decoded in parallel, and `take`-style operations (filter, sort, join)
  gather columns in parallel.
- `writeParquet` writes uncompressed PLAIN files.
- NumPy `.npy` (format versions 1-3, either byte order, C or Fortran order): a 0-D, 1-D, or 2-D
  array becomes columns `column_0`, `column_1`, ...; a 1-D structured array becomes one column per
  field (unnamed padding fields are skipped). `bool` becomes `bool`; signed and unsigned integers
  (a `uint64` above the `i64` range is an error) and `datetime64`/`timedelta64` (raw ticks; NaT is
  null) become `i64`; `float16/32/64` become `f64`; `S` and `U` strings become `str` with trailing
  NULs removed. Object (pickled), complex, sub-array, and 3-D or higher arrays are rejected.

**Errors.** Like a Polars exception, a failing operation prints `DataFrame error: ...` and exits
with status 1. After `setRaiseErrors(false)` it instead returns an invalid frame (`isValid()` is
false) and `dfLastError()` explains why.

**Values, not owners.** `DataFrame`, `LazyFrame`, `Expr`, and the other API types are value structs
around runtime handles, so they copy freely without `<-`. A method takes up to six expressions per
call; chain `withColumns`/`select` calls for more.

**Procedural API.** The earlier handle-based functions remain for existing code: `dfFilter`,
`dfSort`, `dfGroupBy("k", "col:fn,...")`, `dfJoin`, `dfCompute`, `dfGetLong`, and the rest. Their
input and output functions are `dfReadParquet`, `dfReadParquetColumns`, `dfWriteParquet`,
`dfReadCsv`, `dfFromCsv`, `dfWriteCsv`, and `dfToCsv`. Before the Polars-style API these were named
`readParquet`, `readCsv`, ...; those names now return `DataFrame`s.

## 9. JSON, HTTP, and OpenAI-compatible clients

**`std.json`.** `parseJson(text)`, `jsonObject()`, `jsonArray()` return a `Json` handle.
Values are addressed by path: `""` is the root, `a.b` a member, `a[0]` an element, `a[-1]`
the last element, `a["x.y"]` a member with dots in its name (`jsonKey(name)` builds that
step for any string), and `a[]` (setters only) appends. Setters (`set`, `setNull`,
`setObject`, `setArray`, `setJson`, `push`) create missing containers and return the
document, so they chain. `get(path)` is a view that shares the subtree, `copy(path)` an
independent copy. Numbers keep their source text, so 64-bit integers round-trip exactly.
A failed parse gives a `Json` with `isValid()` false; `jsonLastError()` explains it.

**`std.net`.** Blocking TCP sockets for text data: `tcpListen`, `tcpAccept`, `tcpConnect`,
`tcpSend`, `tcpReceive`, `tcpClose` (handles are -1 on failure; run servers on a `std.thread`).

**`std.http`.** `httpRequest(method, url)` builds a request (`header`, `bearer`, `body`,
`json`, `timeout`); `send()` waits for the whole response, `open()` returns once the headers
are in so the body can be read with `nextLine()/line()` or as Server-Sent Events with
`nextEvent()/eventData()`. Shortcuts: `httpGet`, `httpPost`, `httpPostJson`, `fetchText`,
`fetchJson`, `fetchPageText`, `download`. A transport failure gives `status() == 0` and an
`error()` message; `ok()` means a 2xx status. HTTPS uses WinHTTP on Windows and libcurl
(loaded at run time) elsewhere; redirects and gzip/deflate are handled. Requests run on a
worker OS thread and the caller waits cooperatively, so microthreads can have many requests
in flight at once. Crawler helpers: `htmlTitle`, `htmlToText`, `htmlLinks(html, base)`,
`urlResolve`, `urlEncode`, `urlDecode`, `urlHost`, `sameHost`.

**`std.openai`.** `openai(baseUrl, apiKey, model)` or `openaiFromEnv()` (`OPENAI_BASE_URL`,
`OPENAI_API_KEY`, `OPENAI_MODEL`) give a client for any server implementing the OpenAI REST
API (OpenAI, Azure via `header`, Ollama, LM Studio, vLLM, llama.cpp, OpenRouter, ...).
`newChat().system(..).user(..).temperature(..)` builds a conversation; `ai.complete(chat)`
returns a `ChatResult` (`ok`, `error`, `status`, `text`, `finishReason`, token usage, tool
calls), `ai.stream(chat)` a `ChatStream` read with `next()/delta()`. Tool calling:
`chat.tool(name, description, jsonSchema)`; when `result.toolCallCount() > 0`, add
`chat.assistant(result)`, then `chat.toolResult(result.toolCallId(i), output)` per call, and
complete again. Also `ask`, `embeddings`, `models`, and raw `postJson`/`getJson`.

Examples: `examples/web_fetch.csec`, `examples/web_crawler.csec`,
`examples/openai_chat.csec`, `examples/openai_web_agent.csec`.

## 10. Dictionaries and declaration type inference

### 10.1 Declaration type inference

In `val name = expr` and `var name = expr` (also `constexpr val`), the annotation may be
omitted when the type of `expr` is known; the variable or constant then has that type. This
applies to locals, module-level globals, and class fields (`var total = 0`). Literals give
`Int` (or `Long` when the value does not fit 32 bits), `Double` for a decimal literal (`Float`
with the `f` suffix, `1.5f`, or where a `Float` is expected, §14.4),
`String`, `Char`, and `Bool`; calls give the callee's declared return type; operators give
their result type (a comparison or `and`/`or` is always `Bool`, also when the operands are a
mix of `Int` and `Long`; a bitwise operator on mixed integer widths gives the wider type); a
dictionary literal gives its `Dict<K, V>` (§10.2), and `d[k]` gives `V`. An explicit annotation
always wins and the initializer is converted to it (`val wide: Long = 1`). An annotation is
required when the initializer has no type to infer, for example an empty `{}`.

A local initialized with a payload-free variant of a generic enum (`var found = None`) takes its
type arguments from the first later statement of the same function that fixes them: `return x`
(the function's return type), passing `x` to a parameter (`f(x)`, also `&x`), assigning
`x = Some(v)` or the result of a call, or `val y: Option<Int> = x`. Without such a use the
declaration is an error (`cannot infer type argument 'T' of Option.None`). A name that is not
declared anywhere is reported as `undefined name 'x'`.

#### Required constant evaluation

`constexpr def` makes a function eligible for constant evaluation. Ordinary
calls can still receive runtime arguments. Both `constexpr val` initializers
and `constexpr(expr)` require evaluation before code generation.

```tessera
constexpr def factorial(n: Int): Int {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}

def main(): Int {
    constexpr val answer = factorial(5);
    println(answer);
    println(constexpr(factorial(0)));
    return 0;
}
```

The output is 120 followed by 1. Evaluation supports signed 32-bit Int and
Boolean literals, lexical bindings, arithmetic, comparisons, short-circuit
logic, branches, returns and recursive calls. Arithmetic overflow and division
by zero on an executed path are errors. Runtime state, external calls, I/O and
ordinary functions are unavailable. A repeated active call with identical
arguments is a cycle. Each required evaluation allows up to 64 active calls
and 100000 evaluation steps. Ordinary `val` keeps its runtime semantics.

| Native diagnostic | Cause during required evaluation |
|---|---|
| `CE_NONCONST` | A required value is unavailable at compile time. |
| `CE_NOT_ELIGIBLE` | A call targets an ordinary function without `constexpr`. |
| `CE_EFFECT` | An operation such as I/O or an external call is forbidden. |
| `CE_DIV_ZERO`, `CE_OVERFLOW` | The selected path divides by zero or exceeds the signed Int range. |
| `CE_CYCLE` | A constant depends on itself or the same call is already active. |
| `CE_DEPTH`, `CE_BUDGET` | The evaluation exceeds the active call limit or the step limit, respectively. |

### 10.2 Dictionary literals and `Dict<K, V>`

```
dict-lit = '{' [ expr ':' expr { ',' expr ':' expr } [ ',' ] ] '}' ;
type     = ... | 'Dict' '<' type ',' type '>' ;
```

```csec
val ages = {"alice": 30, "bob": 25};                  // Dict<String, Int>
val scores = {"math": [90, 85, 77], "art": [60, 70]}; // Dict<String, Vector[Int]>
val points = {"p": {"x": 1.5, "y": 2.0}};             // Dict<String, Dict<String, Float>>
var counts: Dict<String, Long> = {};
```

- **Parsing.** A `{` in expression position is a dictionary literal when its first top-level item
  is `key: value`, or when it is an empty `{}` used as a value (after `=`, `(`, `,`, `:`, `[`,
  `<-`, `return`); otherwise it is a block. `>>` closing nested type arguments is split into two
  `>`.
- **Typing.** `K` is the common type of the keys and `V` the common type of the values. Integer
  types widen to the wider one, integers mixed with `Float`/`Double` give the floating-point type,
  list literals give `Vector[T]` (whatever their lengths), and nested dictionaries unify
  entry-wise. Other types, class types included, must match exactly (there is no implicit upcast),
  so `{"a": 1, "b": "x"}` is a type error. When the literal initializes a declaration annotated `Dict<K, V>` (or is assigned to a
  `Dict` variable or dictionary element), that type is used and each entry must convert to it.
  `K` must be `Int`, `Long`, `Short`, `Byte`, `Char`, `Bool`, or `String`; `V` may be any type
  that is a scalar or a reference (not a value struct or tuple).
- **Semantics.** A dictionary is a reference value backed by the runtime (`dict_runtime.inc`):
  assignment and argument passing share it, `copy()` makes an independent shallow copy. Entries
  keep insertion order. String keys are compared by content (the dictionary keeps its own copy of
  the key text). List literal values are copied to the heap, so they outlive the function that
  built the dictionary.
- **Operations.** `d[k]` reads (a missing key prints `KeyError: <key>` and exits with status 1);
  `d[k] = v` inserts or replaces; `d[k] op= v` is `d[k] = d[k] op v`; `k in d` / `k notin d`.
  Methods: `size()`/`length()`/`count()` (`Long`), `isEmpty()`, `contains(k)`/`has(k)`/
  `containsKey(k)`, `get(k)`, `get(k, default)`, `remove(k)` (`Bool`: whether it was present),
  `keyAt(i)`, `valueAt(i)`, `copy()`, `clear()`, `toString()`. `print`/`println` and string
  concatenation render a dictionary like Python: `{'a': 1, 'b': [2, 3]}`.
- **Iteration.** `for (k <- d) { ... }` visits the keys in insertion order; `for (k, v <- d)` also
  binds each value. `d.keys()` returns the keys as a `Set<K>` (§10.3).

### 10.3 Set literals and `Set<T>`

```
set-lit = '{' expr ',' [ expr { ',' expr } [ ',' ] ] '}' ;   (* at least one ',' *)
type    = ... | 'Set' '<' type '>' ;
```

```csec
val primes = {2, 3, 5, 7};          // Set<Int>
val one = {42,};                    // a one-element set needs the trailing comma
var seen: Set<String> = {};         // `{}` is an empty set only when the type says Set
```

- **Parsing.** A `{` in expression position is a set literal when its top-level items are separated
  by commas and none of `:`, `;`, `=`, `<-`, `->` appears at the top level before the closing `}`.
  `{x}` without a comma stays a block expression (whose value is `x`), and a block that begins with
  a destructuring assignment (`{ q, r = f(); ... }`) stays a block. An empty `{}` is a dictionary
  unless it initializes or is assigned to something typed `Set<T>`.
- **Typing.** `T` is the common type of the elements (same rules as dictionary keys, §10.2), and
  must be `Int`, `Long`, `Short`, `Byte`, `Char`, `Bool`, or `String`.
- **Semantics.** A set is a shared reference value like a dictionary, keeps insertion order, and
  compares String elements by content. It prints like Python: `{1, 2, 3}`, and `set()` when empty.
- **Operators.** `a | b` / `a union b`, `a & b` / `a intersect b`, `a - b` / `a diff b` /
  `a without b`, `a ^ b` / `a symdiff b` produce a new set; `a == b`, `a != b`, `a <= b` /
  `a subset b`, `a >= b` / `a superset b`, `a < b` / `a properSubset b`, `a > b` /
  `a properSuperset b` are `Bool`; `x in s`, `x notin s`. Both sides must have the same element
  type. (On `Long` bitsets the keyword operators keep their existing meaning.)
- **Methods.** `add(x)` and `remove(x)`/`discard(x)` return whether the set changed;
  `contains(x)`/`has(x)`, `size()`/`length()`/`count()`, `isEmpty()`, `clear()`, `copy()`,
  `elementAt(i)`, `union(s)`, `intersection(s)`, `difference(s)`, `symmetricDifference(s)`,
  `isSubset(s)`, `isSuperset(s)`, `isDisjoint(s)`, `toString()`.
- **Iteration.** `for (x <- s) { ... }` visits the elements in insertion order.

## 11. Rings and fields (`import std.math.algebra`)

Algebraic structures are ordinary values with operator overloading (struct `operator` methods,
including the unary `def operator -(): T`). A structure is created at run time with its parameters
checked; its elements remember the structure, and combining elements of different structures stops
the program with `AlgebraError: ...` (exit status 1).

| Structure | Created by | Element | Operators |
| --- | --- | --- | --- |
| ring Z/nZ (n >= 1) | `integersMod(n)` | `Zmod` | `+ - *`, `/` (by a unit), unary `-`, `** e` (e < 0 uses the inverse), `== !=`; also with a `Long` |
| prime field GF(p) | `primeField(p)` -- `p` must be prime | `Fp` | as `Zmod`, `/` by any nonzero element |
| polynomial ring GF(p)[x] | `F.x()`, `F.constant(c)`, `F.monomial(c, k)` | `PolyFp` | `+ - *`, `/` and `%` (Euclidean), unary `-`, `** e`, `== !=`; with `Long` and `Fp` |
| finite field GF(p^k) | `galoisField(p, k)` or `galoisField(m)` for an irreducible `m` | `GFq` | as `Fp` |

```csec
import std.math.algebra

val F = primeField(7);                 // primeField(8): AlgebraError, use galoisField(2, 3)
val a = F.of(3);
val c = a * F.of(5) + 1;               // 2 (mod 7)
val x = F.x();
val f = x ** 2 + x * 3 + 1;            // irreducible over GF(7)
val K = galoisField(2, 8);             // modulus x^8 + x^4 + x^3 + x + 1
val g = K.generator();
val h = (g ** 7 + g + 1).inverse();
```

- **Arithmetic.** Residues are kept in `[0, n)`; products use 128-bit intermediates, so every
  modulus below 2^63 is exact. Primality is a deterministic Miller-Rabin test for 64-bit integers.
- **Z/nZ** (`IntegersMod`): `of`, `zero`, `one`, `modulus`, `order`, `unitCount` (Euler's phi),
  `isField`. Elements: `value`, `modulus`, `isZero`, `isUnit`, `inverse`, `order`, `toString`
  (`"5 (mod 12)"`).
- **GF(p)** (`PrimeField`): `of`, `zero`, `one`, `characteristic`, `order`, `generator` (a
  primitive root), `x`, `constant`, `monomial`. Elements add `legendre`, `isSquare`, and `sqrt`
  (Tonelli-Shanks; the smaller root).
- **GF(p)[x]** (`PolyFp`): `degree` (-1 for zero), `coeff(i)`, `leading`, `eval(v)`, `derivative`,
  `monic`, `gcd` (monic), `isIrreducible` (Rabin's test), `toString` (`"x^2 + 3x + 1"`).
  Polynomials are runtime handles that are not freed.
- **GF(p^k)** (`GaloisField`): `characteristic`, `degree`, `order`, `modulus`, `zero`, `one`,
  `of(c)`, `of(f)` (the class of a polynomial), `generator` (the class `a` of x),
  `primitiveElement`, `element(packed)`. `galoisField(p, k)` uses the smallest monic irreducible
  polynomial of degree k (ordered by base-p digits). An element is packed in one `Long` (its
  coefficients as base-p digits), so p^(k+1) must stay below 2^62. Elements: `inverse`, `order`,
  `poly`, `packed`, `toString` (in the generator `a`, e.g. `"a^7 + a + 1"`).
- The structures above are values: `GF(7)` and `GF(11)` elements share the type `Fp` and are told
  apart at run time.
- **Type-level moduli.** `Mod<N>` (Z/NZ) and `GF<P>` (the prime field) are template structs whose
  modulus is part of the type: `new GF<7>(3) * new GF<5>(2)` is a compile-time type error
  (`no 'operator*' of GF<7> accepts an operand of type GF<5>`). They have the same operators as
  `Zmod` / `Fp` (and `inverse`, `order`, `sqrt`, `toString`, ...). `GF<P>` checks that `P` is prime
  on use (once per prime, then cached), so `GF<8>` stops with an AlgebraError. Moduli up to 2^63
  are exact: `new GF<9223372036854775783>(...)`.

Template classes and structs (`template<Int N> struct S(...) { def operator +(o: S<N>): S<N> ... }`)
may refer to their own instance type; every instance (`S<7>`, `S<11>`) is a distinct class, and an
operator whose overloads accept none of the right operand's types is a type error. Instances used
while the program is type-checked are registered then and generated with the rest of the code.

## 12. Contracts and static verification (`tess --verify`)

Functions and loops may carry specifications that `tess --verify` proves with the Z3 SMT solver
(an external library, see "Building with Z3" below). Ordinary specifications are erased before
code generation. Registered dispatch functions can also trigger contract checks during compilation.
Only the opt-in runtime dispatcher can lower an eligible extra requirement to a guard.
`assert` is both proved by `--verify` and checked at run time.

### Registered function implementations

```tessera
[@Dispatch]
def product(a: &Tensor<Float, :_m, :_k>, b: &Tensor<Float, :_k, :_n>): Tensor<Float, :_m, :_n> = a @ b

[@Specialize(product, 100, _m == 2 and _k == 2 and _n == 2)]
def product2(a: &Tensor<Float, :_m, :_k>, b: &Tensor<Float, :_k, :_n>): Tensor<Float, :_m, :_n> = a @ b

[@Specialize(product, 50, _k >= 128 and _k % 32 == 0)]
def productTile(a: &Tensor<Float, :_m, :_k>, b: &Tensor<Float, :_k, :_n>): Tensor<Float, :_m, :_n> = a @ b
```

These examples use the same numerical kernel to isolate call selection. The operator `@` itself
has its own lowering. Call the registered function to use dispatch. Use distinct, non-overloaded,
ordinary top-level functions in the same source file. Parameter names, labels, types, mutability,
return types and declared effect sets must agree. Effect declarations are compared as metadata.
The compiler does not infer effects from bodies.

The third argument is a compile-time Boolean expression over named input axes without the initial
colon. All referenced sizes must be positive Int literals in the type checker's shape bindings.
Unresolved or runtime-checked axes cannot establish eligibility. Unsupported expressions,
arithmetic overflow and division by zero cannot establish a match. The highest nonnegative Int
priority wins among eligible implementations. A tie at the highest priority is an error.
Otherwise the API body is the fallback. Selection preserves the public signature and shape checks.

```tessera
[@Dispatch]
def identity(n: Int): Int requires n >= 0 ensures result == n { return n; }

[@Specialize(identity, 10)]
def seven(n: Int): Int requires n == 7 { return 7; }
```

- `--experimental-dispatch` enables extra `requires` clauses and optional target features.
  For example `[@Specialize(identity, 10, true, "avx2")]` requires an explicitly enabled
  feature in the compilation target (use `-march=native` for host features). The shape predicate,
  target feature and all extra requirements must hold together.
  Literal Int and Bool arguments use constant evaluation. With Z3, simple scalar callers can also
  use path and contract facts. The proof pass conservatively excludes mutation, alias operations,
  loops and other calls in that caller. It intersects proofs across visited paths and limits
  candidate queries to 64 per compilation and 25 ms each. Missing proofs leave the API available.
- `--experimental-runtime-dispatch` includes the previous option. When no static candidate wins
  and only one candidate remains undecided, a single comparison of an immutable Int parameter
  against a nonnegative Int literal may guard two direct calls. Arguments are evaluated once.
  The false branch calls the API. There is no runtime solver, tensor copy or input scan for selection.
- `--no-dispatch` disables selection even when experimental flags are set.
  `--trace-dispatch` reports the selected name and conditions or the reason for fallback.

Implementations inherit public requirements and guarantees. The caller is checked against the API.
Public requirements or declared guarantees require a Z3-enabled compiler for automatic verification,
including when selection is disabled. Automatic checking models machine integer wraparound.
Explicit `--verify` keeps its usual integer semantics. The shape predicate is separate from scalar
proofs, so a scalar guarantee must hold without assuming the shape predicate. An absent guarantee
does not imply that numerical equivalence, element preservation or any other property was proved.
The executable examples in `tests/dispatch.py` and `tests/dispatch_domains.py` check direct calls,
exact products for constant matrices, masked attention with absolute tolerance 1e-12 for the
nontrivial probability, and sorted prefixes including duplicates and the untouched suffix.

```
function   = ... 'def' fn-name '(' [ params ] ')' [ ':' type ] { contract | fn-spec | extra } fn-body ;
contract   = ( 'requires' | 'ensures' | 'decreases' ) [ identifier ':' ] expr ;
extra        = 'effects' '{' [ identifier { ',' identifier } ] '}'
             | ( 'cost' | 'memory' ) 'O' '(' cost-sum ')'
             | 'parallelizable' ;
cost-sum     = cost-product { '+' cost-product } ;
cost-product = cost-atom { '*' cost-atom } ;
cost-atom    = identifier | dec-int | '(' cost-sum ')' ;
fn-spec    = '[%' { contract [ ';' ] } '%]' ;
while-stmt = 'while' '(' expr ')' { loop-spec | loop-block } block ;
for-stmt   = 'for' '(' identifier '<-' iterable ')' { loop-spec | loop-block } block ;
loop-spec  = ( 'invariant' | 'decreases' ) [ identifier ':' ] expr ;
loop-block = '[%' { loop-spec [ ';' ] } '%]' ;
assert     = 'assert' '(' expr [ ',' expr ] ')' ;
```

`requires`, `ensures`, `invariant`, `decreases`, and `result` are contextual words: they keep
working as ordinary identifiers elsewhere. A clause expression ends where the body starts (`{`, or
`=` for an expression body), so `def twice(x: Int): Int requires x < 1000 = x * 2` is valid.

A function or method with a body may include any subset of the four metadata clauses,
each at most once, in any order among inline contracts and specification blocks.
They are contextual only after the complete signature, outside `[% ... %]`.
External declarations and lambdas retain their existing syntax.

`effects { IO, Allocate }` lists distinct, case-sensitive names with no trailing comma.
`effects {}` explicitly claims no effects. An omitted clause makes no claim.
`cost O(n * m)` and `memory O((n + m) * 2)` use symbolic identifiers and unsigned
decimal integers. Names need no declaration or registry. Calls and assignments are invalid.
`parallelizable` marks a candidate. These four annotations are unverified documentation.
They do not change overload resolution, Z3 assumptions, generated code, ABI or scheduling.

```ts
def keep(cost: Int): Int requires cost > 0 cost O(cost) effects {} = cost;
```

Long specifications can be grouped in a `[% ... %]` block between the signature (or loop header)
and the body. Everything inside `[% ... %]` is specification only and is never compiled. Inline
clauses and blocks can be mixed; `;` between clauses in a block is optional. A clause may be named
(`ensures nonneg: result >= 0`); diagnostics then show the name.

```csec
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

```csec
def safeDiv(a: Int, b: Int): Int
    requires b != 0 and !(a == -2147483648 and b == -1)
    ensures result * b + a % b == a
{
    return a / b;
}

def sumTo(n: Int): Int
    requires 0 <= n and n <= 10000
    ensures result == n * (n + 1) / 2
{
    var s = 0;
    var i = 0;
    while (i < n)
        invariant 0 <= i and i <= n
        invariant s == i * (i + 1) / 2
        decreases n - i
    {
        i = i + 1;
        s = s + i;
    }
    return s;
}
```

### 12.1 What is checked

For every function defined in the input file (imported modules contribute only their contracts):

- `requires` clauses must be satisfiable together (otherwise the function can never be called);
  they are assumed in the body.
- every `return` (and the end of a `Unit` function) satisfies each `ensures`; `result` is the
  returned value;
- every `assert(c)` holds where it is reached; afterwards `c` is assumed;
- every call to a function with contracts satisfies the callee's `requires`; the result is known
  only through the callee's `ensures` (calls are verified modularly); a callee without contracts
  returns an unknown value. A variable passed as `&mut x` has an unknown value after the call,
  constrained only by the callee's `ensures` (where the parameter names its value after the call);
- the function's own clauses are well defined: no division by zero, and every call inside them
  satisfies the callee's `requires`. Each `requires` may assume the ones before it, each `ensures`
  the `requires` and the `ensures` before it, and each `invariant` the invariants before it;
- recursion: a function in a recursion cycle (direct, or through other functions) that has
  `decreases` measures must make them smaller at every recursive call, in the lexicographic order
  on non-negative integers (the first measure decreases and stays non-negative, or stays equal and
  the next one decreases, and so on). Every function in the cycle needs the same number of measures.
  A recursive function without `decreases` is verified, but its termination is not (a note);
- integer division and remainder: the divisor is not zero, and `MIN / -1` does not occur;
- shifts: the amount is in `[0, width)`;
- integer arithmetic does not overflow its type (`Int` is 32-bit, `Long` 64-bit, `Short` 16-bit,
  `Byte`/`Char` 8-bit), and values are not narrowed to a type that cannot hold them;
- loops: each `invariant` holds on entry and is preserved by an iteration that starts from an
  arbitrary state satisfying the invariants and the loop condition; after the loop the invariants
  hold and the condition is false. A `decreases` measure is non-negative at the start of an
  iteration and strictly smaller at its end, so the loop terminates. A range loop
  `for (i <- a to b)` also has the implicit invariant `i >= a`; a loop without invariants is still
  checked, but nothing is known afterwards about the variables it assigns (reported as a note);
- `if` conditions that are always true or always false at that point are reported as warnings.

A failed check is reported with the file and line and, when the solver found one, a
counterexample: the parameters' values and the local variables at that point:

```
02_contract_errors.csec:12: error: 'a + b' may overflow Int
    counterexample: a = 2147483647, b = 1
```

`tess --verify` exits with status 1 when there is an error, 0 otherwise (warnings and notes do not
fail). No code is generated in this mode.

#### 12.1.1 Tensor shape contracts

In `requires` and `ensures`, `extent(t, axis)` denotes the length of one axis as a `Long`.
The first argument must name a read-only tensor parameter or, in `ensures`, a tensor
`result`. The axis is a zero-based decimal integer literal strictly below the rank.
Rank-zero tensors have no such axis. This form is available in safe, synchronous,
non-overloaded top-level functions with a body. They must be called directly.
A user declaration named `extent` keeps its ordinary meaning.

```csec
def flip(a: &Tensor<Double, :_m, :_n>): Tensor<Double, :_n, :_m>
    ensures extent(result, 0) == extent(a, 1)
    ensures extent(result, 1) == extent(a, 0)
{
    return transpose(a);
}
```

`--verify` models shapes for these functions and the calls needed to check them.
Repeated dimension names in a signature share an axis value within that function.
Symbolic input lengths range from zero through 2^59. A slice can be empty, while a
constructor requires positive lengths for its allocated axes. For at most one unknown
axis, the input model uses the total element limit as well. With several unknown axes
the bounds are independent, so a counterexample can include an infeasible total size.
The verifier checks the axes of the actual return expression on each reachable path.
At a direct call it checks the input rank, fixed and repeated dimensions and `requires`
before using the signature's named bindings and the callee's `ensures`. State the
axis relationships needed by callers explicitly, especially for a fixed-only return type.

- The default rules cover tensor construction, shape-preserving operations, transpose,
  adjoint, elementwise operations with equal shapes, matrix multiplication, `addAxis`,
  unit-step slices and `reshape` with at most one unknown input axis and positive literal targets.
  For two symbolic output dimensions, a zero axis or bounds of 2^29 and 2^30 in either
  order suffice to prove the allocation limit without symbolic multiplication.
- `--verify --experimental-verify-shapes` also allows prefix or suffix broadcasting in
  LaTeX arithmetic and tensor `frac`, positive strided slices, multiple unknown input axes for
  `reshape`, and symbolic products and divisors in extent clauses. Allocation and reshape
  element counts are checked without wrap-around even under `--verify-wrap`.
- An unsupported shape operation, an unresolved dependency, a solver timeout or more than
  256 live paths makes the shape proof inconclusive and verification fails. A proof
  concerns metadata only. It does not establish element values, memory availability or
  termination. Ordinary compilation emits no `extent` call and retains runtime checks.

The [matrix product](examples/tensor_shape_contracts.csec) runs under `--verify`.
The [reshape example](examples/tensor_shape_reshape.csec) uses
`--verify --experimental-verify-shapes` to check that the caller supplies six
elements and that reshaping them to 3 × 2 preserves the element count.

`--verify --verify-stats` prints one line to standard error for a completed verification.
`type_us` measures the type-checking stage. `verify_us` includes analysis and solving before
diagnostic output. `solver_us` counts time in solver checks, excluding dispatch probes.
The line also reports query, unknown, timeout and simplification counts, the per-query
timeout in milliseconds and the linked Z3 version.

### 12.2 Integer semantics

- **Default:** integers are mathematical integers constrained to their type's range, and every
  operation must provably stay in range (an overflow is an error). As long as no overflow is
  reported, this agrees with the compiled program. Contract expressions (`requires`, `ensures`,
  `invariant`, `decreases`) are evaluated with mathematical integers without overflow checks,
  so a specification such as `s == i * (i + 1) / 2` means the mathematical value.
- **`--verify-wrap`:** integers are bit-vectors of their width and wrap around exactly as the
  compiled program does (for code that relies on wrap-around, such as hashing); overflow is not an
  error. `--verify-overflow` additionally reports where it may happen. Non-linear bit-vector
  arithmetic (`*`, `/`, `%` on unknowns) can be much harder for the solver in this mode.
- `--verify-timeout <ms>` sets the per-check solver time limit (default 10000). A check the solver
  cannot decide in time is reported as an error with "could not decide"; nothing is assumed proven.

### 12.3 Specification functions, lemmas, and ghost code

A `[% ... %]` block can also hold specification-only declarations and statements:

```
spec-decls = '[%' { ( 'def' | 'lemma' ) fn-decl-rest } '%]' ;   (* at the top level *)
fn-spec    = '[%' { contract [ ';' ] | 'def' fn-decl-rest } '%]' ;
ghost      = '[%' { statement } '%]' ;                          (* as a statement *)
```

- **Specification functions.** A `def` in a top-level `[% ... %]` is a specification function. Its
  body must be a single expression (`= e` or `{ return e; }`, branching with `if (c) { a } else
  { b }`), and it is the function's definition: the verifier knows `f(x)` exactly, not only through
  an `ensures`. Integers in it are mathematical (no overflow). A recursive specification function
  needs `decreases`; without it the definition could contradict itself, so it is an error and the
  function is treated as unknown. A `def` inside a function's `[% ... %]` is local to that
  function's clauses and ghost code and may use the function's parameters.
- **Lemmas.** `lemma name(params) [% requires ... ensures ... decreases ... %] { ... }` declares a
  fact (`ensures`) under assumptions (`requires`); its body, ghost code, is the proof and is
  verified like a function body. Calling a lemma in ghost code checks its `requires` and adds its
  `ensures` as a fact. A lemma that calls itself is a proof by induction; its `decreases` makes
  sure the induction is well founded.
- **Ghost code.** A `[% ... %]` statement inside a function body runs only in the verifier:
  `var`/`val` declarations (ghost variables, which stay visible after the block), assignments to
  ghost variables, `assert`, `if`, and lemma calls. Ghost code cannot assign variables of the
  compiled program, and compiled code cannot read ghost variables.

Only specifications (clauses, specification functions, lemmas, ghost code) may call a
specification function or a lemma. An ordinary function may be called from a specification too,
but its result is known only through its `ensures`. The compiler checks the types of all
specification code and then removes it; it never reaches code generation.

```csec
[%
    def tri(n: Int): Int
    [% requires n >= 0; decreases n %]
    {
        return if (n == 0) { 0 } else { n + tri(n - 1) };
    }

    lemma triFormula(n: Int)
    [% requires n >= 0; ensures 2 * tri(n) == n * (n + 1); decreases n %]
    {
        if (n > 0) { triFormula(n - 1); }
    }
%]

def closedForm(n: Int): Int
[% requires 0 <= n and n <= 1000; ensures result == tri(n) %]
{
    [% triFormula(n); %]
    return n * (n + 1) / 2;
}
```

### 12.4 Modelled fragment

For `Float` and `Double`, the verifier uses Z3 floating-point values, including
signed zeros, infinities and NaNs. It models decimal literals, variables, unary
negation, `+`, `-`, `*`, `/`, ordered comparisons and conversions between these
two formats. For example, `0.1 + 0.2 > 0.3` holds in binary64. An unmodelled
floating-point operation (such as a call to `sqrt` without a postcondition) or a
conversion from mathematical integers to floating point produces an error.

Modelled: `Int`, `Long`, `Short`, `Byte`, `Char`, `Bool` locals and parameters; literals;
arithmetic, comparison, logical (`and`, `or`, `!`, `implies`, `iff`, `xor`), and bitwise operators;
`val`/`var`, assignment (`=`, `op=`, `++`, `--`), `if`/`else` (also as an expression), `while`,
range `for`, `return`, `assert`, calls to top-level functions.
[Tensor shape contracts](#1211-tensor-shape-contracts) also model axis lengths.
An unsupported operation in a shape proof makes verification fail as inconclusive.
The scalar verifier generally treats unmodelled values as unknown and lists them
in notes. Methods of classes and structs are not verified yet.

### 12.5 Building with Z3

Z3 is an external C++ library. `scripts/fetch_z3.ps1` (Windows) or `scripts/fetch_z3.sh` (macOS,
Linux) downloads the official release into `deps/z3` (the Windows script checks its SHA-256); CMake
then finds it (`CSEC_WITH_Z3=AUTO`, or set `Z3_ROOT`; a system install is found too) and copies
`libz3.dll` next to `tess.exe`. Without Z3, `tess` builds normally and `--verify` reports that it
is unavailable.

`-DCSEC_Z3_LINK=STATIC` links a static Z3 into tess and into the System.Native runtime instead,
so neither needs the shared library at run time (the default, `SHARED`, links `libz3`). The official
releases ship no static library; `scripts/build_z3_static.ps1` / `scripts/build_z3_static.sh` build
one from the same Z3 version into `deps/z3-static` (on Windows matching tess's C runtime:
`-Config Debug` or `-Config Release [-DllCrt]`).

The self-hosted compiler accepts all of this syntax: it drops the specification clauses and
`[% ... %]` blocks and compiles `assert` as a run-time check (§5).

## 13. Logic and proofs (`import std.logic`)

`std.logic` makes formulas values, decides them with the Z3 solver, and checks proofs in a small
LCF-style kernel.

- **Formulas and terms.** `prop(name)` is a proposition, `intVar(name)` an integer variable,
  `intVal(n)` an integer constant, `trueFormula()` / `falseFormula()`. Terms combine with `+ - *` (also
  with a `Long`) and unary `-`; comparisons `== != < <= > >=` build formulas; formulas combine with
  `&`, `|`, `!`, and the methods `implies` and `iff`; `forAll(x, f)` and `exists(x, f)` quantify an
  integer variable. Integer terms are mathematical integers (no overflow). Formulas are hash-consed:
  `f.sameAs(g)` is syntactic equality; `f.substitute(x, t)` substitutes without capture.
- **Decision.** `isValid(f)`, `isSatisfiable(f)`, `counterexample(f)` (an assignment making `f`
  false, `""` if valid), `model(f)` (one making it true), `equivalent(f, g)`. An undecided query
  counts as "not proved". Z3 is loaded when first needed: `libz3` next to the program, on the
  library path, or named by `CSEC_Z3_LIBRARY`; `z3Available()` tells whether it was found.
- **Theorems.** A `Thm` is `hypotheses |- conclusion` and can only be produced by the kernel's rules:
  `assume(f)`, `trueIntro()`, `impIntro(a, t)` (discharges `a`), `impElim`/`modusPonens`,
  `andIntro`, `andElim1`, `andElim2`, `orIntro1(t, b)`, `orIntro2(a, t)`, `orElim(tOr, fromA, fromB)`,
  `notIntro(a, t)`, `notElim(tA, tNotA)`, `exFalso(t, f)`, `byContradiction(a, t)` (classical),
  `iffIntro`, `iffElim1`, `iffElim2`, `allIntro(x, t)` (x not free in the hypotheses),
  `allElim(t, witness)`, `existsIntro(f, witness, t)`, `refl(t)`, `rewrite(eq, t)`, and
  `decide(f)`, which adds `|- f` when Z3 proves `f` valid and marks the theorem (and every theorem
  derived from it) as relying on that oracle (`usesOracle()`, printed as `[by Z3]`). A rule applied
  to theorems of the wrong shape stops with `LogicError: ...`. `t.isProofOf(f)` is true for a closed
  theorem whose conclusion is exactly `f`.

```csec
val p = prop("p");
val q = prop("q");
val h = assume(p & q);
val swap = impIntro(p & q, andIntro(andElim2(h), andElim1(h)));
swap.toString();                          // "|- p & q -> q & p"
isValid(forAll(intVar("x"), intVar("x") * intVar("x") >= intVal(0)));   // true
```

The kernel is independent of `tess --verify` (§12): contracts are proved by the verifier, while
`std.logic` reasons about formulas a program builds. Like other struct-based modules, it is
native-only (§5).

## 14. Calls, loops, literals and memory

### 14.1 Default and named arguments

A parameter may declare a default, `def f(x: Int, k: Int = 2)`; every parameter after one with a
default needs one too, and a default may not refer to other parameters. A call may name
arguments, `f(1, k = 3)`; named arguments follow the positional ones, in any order. The type
checker rewrites each call that omits an argument or names one into a positional call once it
knows the call's target: a declared function (a local closure of the same name is not one), a
function of an `object`, the constructor of `new C(...)`, or a method of the receiver's class —
the most derived class that declares it, including enum methods; for an interface-typed receiver,
the interface's declaration. Calls in template bodies, which are not type checked, are matched by
name where the target is certain: functions (before methods of the class, as calls resolve) and
constructors unless a local or field of the template has the name, methods of `this`/`super`,
methods of a parameter or local whose every declaration in the body names one non-template class
or interface (`c: Cache`, `val c = new Cache(...)`), and object functions; a named argument in any
other call there is an error. Named arguments move to
their parameter's position and each omitted one becomes a copy of its default, evaluated at the
call site (in parameter order). A field of the class declaring the method, named in its default,
is read from the receiver (`c.m()` uses `c.k`, `this.m()` uses `this.k`; a default naming a field
needs a named receiver or `this`; an argument name inside a default, `g(k = 1)`, is not a read); any other name the call site shadows with a local is an error. A named argument that is never matched fails the
compilation. When several overloads accept the call they must agree on parameter names and defaults.
A named argument to anything else is an error.

A call through a local closure uses the local binding even if a global function has the
same name. For an ordinary overloaded function, the argument count and the types known
at the call site restrict which parameters can supply context to literals. For example,
given `pick(ui8)` and `pick(String)`, `pick(17)` uses the `ui8` context and `pick(256)`
is out of range. With `pick(Array[Int])` and `pick(String)`, `pick([])` has an integer array
argument. These choices are independent of declaration order. The selected signature
determines the result type and ownership transfers. Given `take(Int)` and `take(box Int)`,
use `take(n)` for an `Int` and `take(<- b)` to transfer a `box Int`.

### 14.2 Loops

`break` leaves the innermost `while`/`for` loop and `continue` starts its next iteration (the
increment of a range loop still runs). Both drop the owned locals of the scopes they leave. Either
outside a loop is an error. `for (x <- e)` iterates an array whose length is known at that point
(a literal, also once bound to a name, a fixed-size array, or a `map`/`filter` result), a range,
a `Dict` or a `Set`; iterating any other value is a type error, and an array whose length is not
known there falls back to the array's runtime length (§14.7). For the ownership checker a
`break` carries the body's moves past the loop.

### 14.3 Logical operators

`&&` and `||` are the keywords `and` and `or`.

#### Global and custom operators

A top-level `def operator` takes one operand for a unary operator or two for an
infix operator. At least one operand must have a user-defined class or struct
type. The operand order is significant. A matching member of the left operand
takes priority, followed by a global overload and then the built-in operation.
Global overloads use ordinary function conversion costs. Duplicate signatures
and ties for the best global match are errors.

```csec
struct Digit(value: Int) {}
def operator *(n: Int, d: Digit): Int = n * d.value
def operator *(d: Digit, n: Int): Int = n * d
```

An operand can name a concrete template instance such as `Wrapper<Int>`.
An operator template can instead infer its type parameter from the operands.
Repeated uses of a parameter must agree. A concrete overload for the same
signature takes precedence over the template.

```csec
template<typename T>
struct Wrapper(value: T) {}

template<typename T>
def operator *(lhs: T, rhs: Wrapper<T>): T = lhs * rhs.value
```

For `10 * new Wrapper<Int>(3)`, both operands bind `T` to `Int` and the
result is `30`. The self-hosted LLVM path supports a single type parameter
on these records with an explicit simple type argument.

The declaration of a new symbol specifies its position and, for infix
operators, its precedence group. The implementation is a separate function.
Declarations apply throughout the source file. Each new symbol has one position.
Adjacent operator characters such as `!!` can form a new symbol. Mathematical
symbols in U+2200–U+22FF and U+2A00–U+2AFF are operator tokens.

```csec
precedencegroup Join {
    higherThan: Multiplication;
    associativity: right;
}
infix operator ⊗: Join;
postfix operator !!;
prefix operator ~;
def operator ⊗(a: Digit, b: Digit): Digit = new Digit(10 * a.value + b.value)
def operator !!(a: Digit): Int = a.value + 1
def operator ~(a: Digit): Int = 9 - a.value
```

Here `2 * a ⊗ b ⊗ c` groups as `2 * (a ⊗ (b ⊗ c))`. The built-in arithmetic
groups, from weakest to strongest, are `Shift`, `Addition`, and `Multiplication`.
They associate to the left. Existing `**` stays in `Multiplication`. A new
group can use `higherThan` and `lowerThan` with comma-separated group names.
Cycles and unknown groups are errors. Associativity is `left`, `right`, or
`none` (the default). Parentheses are required when chaining non-associative
operators or mixing groups with no declared ordering. Prefix and postfix
operators bind more tightly than these infix groups.

### 14.4 Decimal literals

Scalar integer literals accept binary, octal and hexadecimal prefixes in
either case. Prefixes require digits of their base. A leading zero alone
selects legacy octal when all digits are octal (`052 == 42`). Unprefixed
digits including 8 or 9 are read in decimal (`08 == 8`). Non-type integer
template arguments, constant evaluation, lattice dimensions and integer
literals in LaTeX expressions follow these rules. Integer template arguments
must fit in a signed `Long`. Each lattice dimension and the accumulated atom
and bond counts must fit in a nonnegative `Int`. Exponents
must have at least one digit after the optional sign.

A dot before a member name starts a separate token. For example, the
lexer reads `42.foo()`, `1.e()` and `1.f()` as an integer followed by a
member call. `1.f` is a floating-point literal and `1.e-2` has an exponent.
Two consecutive dots in `0..10` form the range operator.

Float and Double use IEEE 754 binary32 and binary64 respectively. Decimal literals
round directly to the target type, nearest with ties to even. The same rule applies to
JSON numbers read with `getFloat` and `getDouble`. Strict matching accepts nonzero
subnormals and rejects overflow and nonzero numbers that round to zero.

For a shortest round-trip decimal use `${x:r}`. For example, `${0.1f:r}` produces
`0.1`, and `${123.1:.20f}` produces `123.09999999999999431566`. Round-trip output
preserves negative zero as `-0`. Read it back as a floating-point number of the
same type. JSON `putFloat` and `putDouble` use that type's shortest representation.
Plain printing and string concatenation use the same shortest representation.
Use `${x:.6f}` for six digits after the decimal point.

A decimal literal is a `Double`; `1.5f` (also `1e3f`) is a `Float`. Where a `Float` is expected —
an annotated `Float` declaration, a `Float` parameter, return value or assignment target, or the
other operand of an arithmetic or comparison operator whose operand is a `Float` — a literal
expression (decimal and integer literals, unary minus, `+ - * /`, and operands already `Float`)
is evaluated as a `Float`.

### 14.5 Closures

A lambda literal that outlives the frame creating it — returned (directly, or as the value of a
local that is returned), or stored in an object, enum value, array, dictionary, tuple or field —
allocates its closure and captured values on the heap; other lambdas stay on the stack. Such a
lambda must capture by value: an escaping `[&]` lambda is an error. Captured variables are found
in every construct of the body.

### 14.6 Automatic drop

Under strict ownership, a local initialized with `new C(...)` of a reference class (not a struct
or enum) is freed when its scope ends — at the block end and on every `return`, `break` and
`continue` leaving it — if each later use in its scope leaves it the only owner: a call of a
method that does not return, store or capture `this` or one of its fields (directly, through the
methods it calls on `this`, or in an override of a subclass), a field read, a borrow `&`/`&mut`, a move `<-`, `free`, `return`, `==`/`!=`, or printing. A
move or `free` clears the local's drop flag, so a value moved on some paths is freed exactly once.
Any other use (a lambda capture, an array element, ...) leaves the local to explicit `free`. The
objects its fields own are released when the owner is dropped.

### 14.7 Array literals and length

`new T[]` and `new T[0]` both create an array of length zero with element type `T`.

`[n .. m]` creates an `Array[Int]` containing every integer from `n` through `m` in
ascending order. Both bounds are `Int` expressions, evaluated once each from left to right.
Spaces around `..` are optional. `[3..3]` yields `[3]` and `[3..2]` yields an empty array.

```csec
val count = 4;
val indices = [0 .. count - 1];
val squares = map (i <- indices) { i * i; };
```

The brackets are required. The `to` and `until` forms remain specific to `for` headers.

Array method chains evaluate left to right. `xs.map(expr)` evaluates `expr` once per element
in index order and produces a new array. Each `_` in the expression denotes the current item
of the innermost map. An expression without `_` is evaluated for every item, including when
it reads a file. Empty inputs produce empty outputs without evaluating the body.
`rows.flatten` and `rows.flatten()` concatenate one level of scalar or string arrays in order.
`text.toInt` and `text.toInt()` use the same decimal conversion as `parseInt(text, 0)`.
`File.readline()` is an alias for `readLine()`.

```csec
val squares = [1..3].map(_ * _);
val values = "1,2,3".split(",").map(_.toInt).map(_ + 1);
val chunks = [0..chunkCount-1].map([0..height-1].map(fp.readLine().split("\t").map(_.toInt)).flatten);
```

#### Method pipelines

The forward pipe `value >>| f(args)` inserts the value as the first function argument.
The reverse pipe `f(args) <<| value` has the same effect. A declared top-level function
takes precedence. Tuple inputs retain their argument expansion.

For a single input and no matching function name, the following stages call a method on
the input. A stage with no arguments can omit parentheses.

- Arrays accept `map(expr)`, `filter(predicate)` and `flatten`.
- Strings accept `split`, `replace`, `trim`, `toUpper`, `toLower`, `toInt` and `isBlank`.
- Files accept `readLine`, `readline`, `readLines`, `readText` and `readBytes`.

`xs.filter(predicate)` evaluates a Boolean expression once per element. It returns a new
array of the matching scalars or strings, in input order. Inside a map or filter, `_`
denotes the current element of the innermost operation.

```csec
val positive = fp.readLine()
    >>| split("\t")
    >>| map(_.toInt)
    >>| filter(_ > 0);
val odds = filter(_ % 2 == 1) <<| [1..5];
```

An empty literal takes its element type from the expected array type. For example,
`val names: Array[String] = [];` creates a string array of length zero.
Without an expected element type, `val names = [];` is a type error.

Every array the compiler creates (a literal, `new T[n]`, a `map`/`filter`/`pmap` result, a list
stored in a dictionary) stores its element count in the 8 bytes before element 0; the array value
still points at element 0, so indexing and external calls are unchanged. `a.length` (also
`a.size`, `a.count`) reads it as a `Long`, for any array value including an `Array<T>` parameter;
a `filter` result reports its surviving count. Arrays made outside compiled code (a pointer
returned by an external C function) have no such header.

## 15. Enums and pattern matching

### 15.1 Declarations and values

`enum E<T...> implements I, ... { V1(field: Type, ...), V2, ...; [override] def m(...) ... }`
declares variants, optionally implemented interfaces, and methods. Each type parameter may be
written with the optional `typename` prefix. Variant payload fields are declared by name and type,
then supplied positionally when constructing a value; variants are separated by commas or
semicolons. Enum methods may use `override`. Before type checking an enum lowers to a struct — a
class when a variant field mentions the enum itself (a recursive enum) — whose fields are a tag and
the fields of every variant. Values are built as `E.V(args)`, `V(args)` or `V` (when exactly one
enum has a variant `V` and no variable, function or class of that name is in scope; otherwise
`E.V` is required and an ambiguous bare name is an error). A generic enum's type arguments are
taken from the expected type (an annotated declaration, a parameter, a return value, an
assignment target, a field of an enclosing variant) or inferred from the payload, or written:
`Option<Int>.None`.
Enum values are immutable and Copy (a recursive enum shares its heap nodes). `==`/`!=` compare
enums without fields by variant; comparing enums with fields is an error. Every enum without its
own `toString()` gets one printing the variant and its fields (`Rect(2, 3)`);
`println` and string concatenation call `toString()` on any class value that has one.

### 15.2 Patterns

`case p1 | p2 if guard => result`. A pattern is `_`; a literal (also `-1`) or regex literal,
compared with the value; a name — on an enum value a variant name if the enum has one (a variant
of another enum is an error), otherwise a binding of the value (on a non-enum value an existing
variable's name compares with it); or a variant with one sub-pattern per field, `Rect(w, _)`,
`Some(Some(x))`, also written `E.V(...)`. A variant name without sub-patterns matches every value
of that variant. Alternatives joined with `|` bind no variables. The guard sees the bindings.

After `=>`, an arm accepts an expression, a single statement, or a block. A single
statement has the same scope and control flow as a block containing just that
statement. For example, `case 0 => return 10;` exits the enclosing function,
while `case 0 => 10` supplies the value of the match. Use braces for multiple
statements. A line break alone does not delimit an arm.

Only arms that can reach the end of the match contribute to its result type.
An arm that returns from the function on every path checks its return value
against the function's return type. For example, in an `Int` function,
`n match { case 0 => return 1; case _ => println("retry"); }` continues
with `Unit` when `n` is nonzero. Arms that produce values must still agree
on a compatible result type.

### 15.3 Evaluation and exhaustiveness

The matched value is evaluated once; cases are tried in order; a case matches when one of its
patterns matches and its guard (if any) is true. A value no case matches stops the program with
`AssertionError: no case of the match matched the value`. A match on an enum value is checked
for exhaustiveness over nested patterns, counting cases without a guard: when some value is not
handled, the error names one, e.g. `Both(Some(_), None) is not handled`.

### 15.4 Option, Result and `?`

In type positions, `T?` is shorthand for `Option<T>`. Both spellings denote the
same type. For example, `struct Gear(var head: Item? = None);` initializes
`new Gear()` with an empty slot. Assign `Some(item)` to fill it. A suffix on
a function's return type applies to that result, as in `(Int) => Item?`.
In expression positions, `e?` retains its propagation semantics.

`Option<T> { Some(value: T), None }` and `Result<T, E> { Ok(value: T), Err(error: E) }` are
declared for every program that mentions them (and does not declare its own). Methods:
`isSome`/`isNone`, `isOk`/`isErr`, `unwrap` (stops the program on `None`/`Err`), `unwrapOr(x)`,
`unwrapErr`. `e?` on an `Option<T>`/`Result<T, E>` value is its payload; on `None`/`Err(x)` the
enclosing function returns `None`/`Err(x)` — it must return an `Option`, or a `Result` with the
same error type.

## 16. Interfaces

`interface I { def m(params): T; def d(): U = expr }` declares methods; a method with a body is a
default. `class C(...) implements I, J`, `struct S(...) implements I` and `enum E implements I`
must provide every method of each interface with the same parameter types and return type (an
inherited method counts); a missing method with a default gets a copy of the default, in which
calls of the interface's methods call this object's. Types that do not conform are errors.
An interface type is a value: a reference to the object (a heap copy for a struct) and a table of
its methods. A value of a type implementing `I` is converted where an `I` is expected (an
annotated declaration, a parameter, a return value, an assignment, an element of an array literal
of `I`, a variant field); calls on an `I` dispatch to the implementing type's method. Interface
values are Copy. `template<typename T: I + J>` bounds a type parameter: the arguments of
`new C<...>` and of calls of template functions (explicit or inferred from a parameter of type `T`)
must implement the bounds.

### 16.1. Struct inheritance

`struct S(params) extends B(name = value, ...) implements I` declares a value type
with one parent struct. The `implements` clause is optional. A class and a struct
cannot extend one another. Cyclic inheritance is an error.

```ts
enum ObjectType { Other, User }
struct Object(type: ObjectType);
struct User(id: Int) extends Object(type = ObjectType.User) {}
```

Parent arguments are named. Each value must be a constant or a child constructor
parameter of the appropriate type. Omitted arguments use the parent's defaults.
Without parentheses after the parent name, the compiler first forwards child
parameters of the same name and type, independently of declaration order.
Unknown names, duplicate arguments and missing required arguments are errors.

The parent is initialized before the child's body fields. Parent fields and
methods are accessible directly on the child. A same-name forwarded parameter
denotes one field. Other field shadowing and method overrides are errors.
An inherited field bound to a constant is read-only. In the example, `new User(7)`
sets `type` to `ObjectType.User`. The generated `copy` (§19) takes only `id`,
so copying cannot change the tag. There is no implicit conversion to the parent
value type. Use an interface for calls that accept several concrete types.

### 16.2. Class and struct fields

Every constructor parameter declares a field. An unmarked parameter such as
`id: Int` is equivalent to `val id: Int`. Use `var` to permit reassignment.
Both forms accept default arguments. A body field requires an explicit
`val` or `var`. A `var` requires an initializer. A typed `val` without an
initializer adds a required immutable constructor parameter after the explicit
parameters, in field declaration order. As with other required parameters,
it cannot follow a parameter with a default value. The parameter is available
to field initializers. Methods cannot assign to it.

For class inheritance, the first constructor parameters of a subclass
provide the parent constructor fields by position. Their types must match.
An omitted integer slot starts at zero. A required reference cannot be
omitted. Access to a constructor field through `super` requires the same
name at the same position. Parent methods use the parent field positions
even when a subclass adds parameters or fields. An overridden method can
call its parent implementation through `super` on the same instance.

```ts
class Player(val id: Int, var level: Int = 1) {
    val maxHealth: Int = 100;
    var health: Int = 100;
}

struct Position(var x: Int, var y: Int, zone: Int = 0);
```

After construction, `player.level = 2` and `player.health = 90` are valid.
Assignments to `player.id`, `player.maxHealth` or `position.zone` are errors.
Code that previously assigned to an unmarked constructor field must declare
that field with `var`. The modifiers apply only to fields. Function and method
parameters and enum payloads keep their existing syntax.

### 16.3. Nested types

A class or struct body can declare classes and structs. A nested type is
public and belongs to its enclosing type. An enclosing instance is never
implicitly captured. Type references inside the enclosing body may use a
short name, even before the declaration. Lookup starts in the innermost
enclosing type. Outside the body, qualify each level with a dot.

```ts
class Graph {
    struct Edge(from: Int, to: Int) {}
    class Node {
        val id: Int;
        def link(to: Int): Edge = new Edge(id, to)
    }
}

def example(): Graph.Edge {
    val node = new Graph.Node(1);
    return node.link(2);
}
```

Two enclosing types may each declare an `Edge`. Two types with the same
name in one body are an error.

### 16.4. Deferred local initialization

A local `val name: Type;` may omit its initializer, subject to the exceptions below. Before a read, every
path reaching that read must have initialized the binding. Before assignment,
every path reaching the assignment must leave it uninitialized. A returning
branch does not reach the join. Compound assignments read the old value.

```ts
def magnitude(n: Int): Int {
    val result: Int;
    if (n < 0) { result = -n; }
    else { result = n; }
    return result;
}
```

A loop cannot initialize a binding declared outside it. A local declared
inside a loop gets a fresh binding on each iteration. A closure cannot
initialize a captured binding. Globals, `constexpr` bindings, borrowed
references, boxes and shared or weak handles require an initializer.

### 16.5. Function-typed val bindings

Function-typed locals and body fields require an initializer by default.
Both `val f = [=](x: Int) -> { return x; };` and an explicitly annotated
`val f: (Int) => Int = [=](x: Int) -> { return x; };` are valid.
Constructor and method parameters still receive their values from the caller.

The experimental option `--experimental-deferred-lambda` permits a typed
function binding to follow the single-assignment rules in §16.4. A body
field with no initializer follows the constructor rule in §16.2. The option
applies to one compiler invocation. Pass it before the program arguments
to Tessera, or after the output mode to the self-hosted compiler.

```sh
tess --experimental-deferred-lambda --run example.csec
csec_selfhost_bootstrap example.csec example.ll llvm --experimental-deferred-lambda
```

```ts
def main(): Int {
    val f: (Int) => Int;
    val offset = 3;
    f = [=](x: Int) -> { return x + offset; };
    return f(2);
}
```

The self-hosted LLVM backend preserves the types of lambda parameters,
captured values and results for `Byte`, `Short`, `Int`, `Long`, `Char`,
`Boolean`, `Float`, `Double` and `String`. A single lambda can mix these
types. Unannotated lambda parameters default to `Int` in this backend.
The same calling convention applies to immediate and deferred bindings.

A callback must match the expected parameter count, parameter types and
result type. A named function can be passed as a callback. A lambda may
capture another closure, including one returned from a function.

```csec
def shift(delta: Double): (Double) => Double {
    return [=](x: Double) -> { return x + delta; };
}

def main(): Int {
    val f = shift(0.25);
    if (f(2.5) == 2.75) { return 0; }
    return 1;
}
```

A returned closure keeps captured strings and value-captured closures alive.
A reference capture cannot escape through a returned closure, including
through an intermediate captured closure. The self-hosted backend supports
class and struct parameters and local captures of their constructor fields.
It rejects returning a closure that would retain a stack-backed object.

## 17. Numerics

### Tensor expressions in LaTeX

Inline and display math accept indexed access, named calls, and ordered
indexed assignment. They lower to ordinary language operations.

```ts
import std.matmul
def main(): Int {
    val a = new Tensor<Double, 8, 16>(2.0);
    val b = new Tensor<Double, 16, 8>(1.0);
    val c = $\operatorname{mm}(&a, &b)$;
    $\forall_{i<8,j<i+1}{c[i,j] = \frac{c[i,j]}{2.0}}$;
    if (c[0,0] == 16.0 and c[0,1] == 32.0) { return 0; }
    return 1;
}
```

`\operatorname{name}(args)` calls an ordinary named function. Its arguments
are math expressions or explicit `&` and `&mut` borrows. Existing overload,
ownership and specialization rules apply. In `x[i,j]` and index bounds, integer
literals keep their integer types. Other formula literals retain math semantics.

A statement beginning with the contextual word `math` and an opening brace
groups formulas without individual dollar delimiters.

```ts
math {
    S := Q K' / \sqrt{8} + M
    P := \softmax_1(S)
    p[h,:,:] = P
    y[:,h*8:h*8+8] = P V
}
```

Each line starts with `name :=`, `target =` or `return` followed by a
formula on that line. End a formula with a newline, a semicolon or the
closing brace. Parentheses, brackets and braces allow continuation lines.
Bindings have the same scope and ownership rules as `val` in the surrounding
block. `=` writes an existing variable, element or slice using ordinary
assignment rules. `return` exits the enclosing function. Statements execute
in order. Outside this form, `math` remains available as an identifier.

In formulas, `A'` is `A^{\top}` and `A^{\odot 2}` squares each element.
`\rsqrt(x)` computes `1.0 / \sqrt{x}`. `\mean_1(x)`, `\sum_0(x)` and
`\max_1(x)` call the corresponding reductions. The decimal suffix is the
zero-based axis removed from the result. `\softmax_1(S)` computes row-wise
softmax for matrices by subtracting each row maximum, exponentiating and
dividing by the row sum of exponentials. Other softmax axes are unsupported.
The [LaTeX tool](docs/math_latex.md) exports blocks to amsmath displays
and reads its own display format back into blocks.

In a standalone math statement, `$xn = x - mu$;` assigns to an existing
mutable variable. An indexed target is also allowed. In a value position,
`val same = $a = b$;` still compares values.

For LaTeX elementwise arithmetic with different tensor ranks, match the
smaller shape against the leading axes first, then the trailing axes.
For an 8×16 matrix, subtracting a length-8 vector subtracts one value per
row and adding a length-16 bias adds one value per column. On an 8×8
matrix a length-8 vector varies by row. Equal ranks require equal shapes.
There is no singleton expansion. Ordinary arithmetic outside math mode
keeps its existing shape checks. Double tensors support elementwise
`\exp`, `\ln`, `\sqrt`, `\tanh` and `\frac`.

`reshape(t, 8, 16)` copies row-major elements into a new tensor. Positive
literal dimensions must preserve the element count. For a multi-axis
write such as `y[:,0:8] = $P V$;`, specify every axis. The right side must
be a scalar or match the slice shape after removing scalar indices.

`$\forall_{i<m,j<n}{y[i,j] = expression}$;` iterates zero-based half-open
ranges in source order, outermost first. Bounds may depend on earlier indices.
Each index variable must be distinct. The body contains statements separated
by `;`, with an optional final `;`. It must include at least one indexed assignment.
`val name = expression` binds an immutable local for the rest of the current
iteration. In `if (condition) a[i] = expression`, a false condition skips both
the target and the right-hand side. For example,
`$\forall_{i<n}{x[i] = x[i] + 1.0; y[i] = x[i]}$;` copies the updated value.
Assignments execute in source order for each index tuple before advancing.
Writes are immediately visible to later assignments and iterations, including repeated writes to
the same element for gradient accumulation. Bounds checks and
mutability rules match ordinary indexed assignment.

Juxtaposition multiplies at the same precedence as `*`. Separate identifiers
with whitespace. `AB` is a single name. `A B` for two matrices performs
matrix multiplication with the contiguous CPU kernel or tiled GPU path.
`2x` and `2(x+1)` use scalar multiplication. A class on the left can implement
`operator *`. If an ordinary multiplication overload does not match, a named
Tensor on the right can bind to an immutable tensor borrow parameter of a
member operator. For example, both `$W_q u$` and `$W_q * u$` apply the
projection in the GPT example while preserving `u`.

| Formula | Meaning with plain tensor operands |
|---|---|
| `$A B$` | Matrix product, inner dimensions must match |
| `$A^{\top}$` | Matrix transpose |
| `$A \otimes B$` | Tensor product, the axes of B follow the axes of A |
| `$A \odot B$`, `$A * B$`, `$A \cdot B$`, `$A \times B$` | Elementwise product |

`$\nabla_{w} loss(w, ids)$` calls `lossGradient(&w, &ids)`. This convention
requires a named gradient function. The differentiated variable must be
the first argument, and all arguments must be variable names. There is no
automatic derivation of arbitrary function bodies.

`std.matmul` exposes `mm(&a, &b, fast = true)` for rank-two Double tensors.
Static shapes select implementations by default. `--experimental-dispatch`
also uses `requires fast == true` to select a higher-priority implementation.
Passing `false` or disabling dispatch keeps the `a @ b` path. See
[the worked model](examples/tiny_gpt/README.md).

### 17.1 Tensor builtins

The [tensor syntax guide](docs/syntax.md#read-only-tensor-views) specifies read-only local slice
borrows (`val v = &m[:, 1]`) and explicit matrix/vector addition
(`addAxis(m, bias, 1)`). Reading `m[:, 1]` by value still makes a copy.
[Named dimensions](docs/named-runtime.md) impose equality constraints at
direct calls. The caller checks unresolved equalities before entering the
callee. Conflicting constants are compile errors. In `requires` and `ensures`,
[`extent(t, axis)`](#1211-tensor-shape-contracts) gives the length of a zero-based axis.

A local read-only view has two sets of bounds. Construction checks that the
selected elements fit the source allocation. An index into the view must
also fit its logical length, even when a larger index would still address
allocated memory. In a free function, the native `sum(v)` and
`innerProduct(v, w)` builtins accept local rank-one `Double` views.
The inner product uses the shorter length. Both reductions visit elements
in increasing logical index order and return zero for an empty range.
See the [executable example](tests/positive/11_tensor/133_view_reduction.csec).

The native compiler's `gpuKernel(a, b, [](x: Double, y: Double) -> { return x + y; })`
builtin maps a single arithmetic return expression over one to 64 equally shaped
`Tensor<Double, ...>` inputs. Each input supplies one scalar parameter. An extra
final `Double` parameter receives the zero-based row-major linear index.
Captures are disallowed. The result is a fresh tensor of the first input's shape.
The call completes synchronously and can use a CPU fallback. See
[GPU kernels](docs/gpu-kernels.md) for the expression subset and execution policy.

For a tensor `t`: `sum`/`mean`/`max`/`min`/`prod(t, axis)` reduce along a constant axis (negative
counts from the last) to a tensor without that axis (a rank-1 tensor gives one element);
`max(t)`, `min(t)`, `prod(t)` reduce all elements to a `Real`; `argmax(t)`/`argmin(t)` give the
flat row-major index (`Long`); `zerosLike(t)`, `onesLike(t)`, `fullLike(t, v)` make a tensor of
`t`'s shape; `fillUniform(t, low, high[, rng])` and `fillNormal(t, mean, sd[, rng])` fill `t` in
place (`rng` is an `Rng.handle` of `std.random`; the shared generator otherwise). Storage is
double for every element type; an element of `Tensor<Int|Long|Float, ...>` reads as that type and
a stored value is converted to double.

### 17.2 `std.random`

xoshiro256** generators: `newRng(seed)` returns an `Rng` (`uniform(low = 0.0, high = 1.0)`,
`int(low, high)` in `[low, high)`, `normal(mean = 0.0, sd = 1.0)`, `chance(p)`, `reseed(seed)`);
equal seeds give equal sequences. `random()`, `randomInt`, `randomNormal` and `setRandomSeed` use
the shared generator, seeded from the clock unless `setRandomSeed` is called.

### 17.3 `std.autodiff`

Forward-mode automatic differentiation: `Dual(v, d)` carries a value and a derivative with
`+ - * /` (with a `Dual` or a `Double` on the right) and unary `-`; `variable(x)`, `constant(c)`,
`dsin`, `dcos`, `dexp`, `dlog`, `dsqrt`, `dpow(x, n)`, `dtanh`, `dsigmoid`; `derivative(f, x)`,
`gradient2(f, x, y)`, `gradient3(f, x, y, z)` and `newton(f, x0, steps)` take a function of `Dual`s.

## 18. Debug information

`tess -g` describes every function, method and lambda and the source line of each statement,
mapped through import expansion to the original file: CodeView with a `.pdb` (linked with
`/DEBUG`) on Windows, DWARF elsewhere. Local variables are not described.

## 19. Syntax sugar (direct compiler)

Each form is defined by the code it stands for. The self-hosted compiler accepts none of them.

### 19.1 Comparison chains

`e0 op1 e1 op2 e2 ... opn en`, with every `op` in `< <=` or every `op` in `> >=`, means
`e0 op1 e1 and e1 op2 e2 and ...`. Each `ei` is evaluated at most once, left to right; evaluation
stops at the first false comparison. Mixing the two directions is a syntax error. The ordering
operators are a type error on `Bool` operands.

### 19.2 `is`

`e is P` (with `|` alternatives allowed) is a `Bool`. When an `if` condition is a conjunction
`c1 and ... and cn` and some `ci` is `e is P`, the variables of `P` are in scope in `c(i+1)...cn`
and in the `then` block; the `if` is rewritten to a `match` on `e`, and the `else` block runs when a
pattern does not match or a condition is false. Elsewhere `e is P` binds nothing usable.

### 19.3 `val P = e else B`

`P` is a variant pattern (`V(...)` or `E.V`). If `e` matches, the variables of `P` are in scope for
the statements that follow in the enclosing block; otherwise `B` runs. `B` must end with `return`,
`break` or `continue` (or an `if`/`else` whose branches all do). `var` is rejected.

### 19.4 `??`

`e ?? d` requires `e: Option<T>` or `Result<T, E>` and `d: T`. It yields the payload of `Some`/`Ok`,
and otherwise evaluates `d`. It is right-associative and binds more loosely than `>>|` and more
tightly than assignment.

### 19.5 Short lambdas

`(x1[: T1], ...) -> body`, where `body` is a block or an expression, is `[=](x1[: T1], ...) -> { body }`.
An assignment, `++` or `--` whose target is a captured variable is a syntax error.

### 19.6 Compound assignment

`t op= v` for `op` in `** << >> & | ^` assigns `t op v` to `t`. `<<= >>= &= |= ^=` need an integer
target. `**=` evaluates `t` twice when `t` is not a plain name.

### 19.7 String interpolation

In a plain string literal, `${expr}` is replaced by `+ (expr) +`, and the literal starts with its
first fragment (possibly `""`), so the result is a `String` whatever the type of `expr`.
`${expr:spec}` stands for `+ __fmt(expr, "spec") +`, where `__fmt` is defined for `Int`, `Long`,
`Double`, `Float`, `String`, `Bool` and `Char` by the runtime functions `csec_format_i64`,
`csec_format_double` and `csec_format_string`. Character literals and block comments inside an interpolation
can contain braces and quotes without ending the expression. For example,
`"${42 /* } */:>4d}"` produces `"  42"`. The spec starts at the first `:`
outside brackets, quoted literals and block comments that is followed by a valid spec (see `docs/grammar.md` 1.2). Width and precision count
Unicode code points. A fill character followed by an alignment marker belongs
to the format spec even when it is a brace or a quote. For example,
`"${42:{>4d}"` produces `"{{42"` and `"${42:}<4d}"` produces `"42}}"`.

### 19.8 Struct `copy`

Under strict ownership, a struct containing an owned field is move-only. This
also applies when the owner is nested in another struct. The rule is independent
of `val` and `var`. A `val` binding cannot be reassigned, but an array element
or a `var` field reached through it can be updated.

```ts
struct Inventory(var items: Array[Int]);
val items = new Int[4];
val bag = new Inventory(<- items);
bag.items[0] = 42;
val next = <- bag;
```

Moving a named owner consumes the source. A temporary such as `new Int[4]`
can be passed directly. Assigning an owned field to itself or another owner
is rejected. Replacing it with a fresh value releases its previous contents.

When a program calls a method named `copy`, every copyable `struct S(f1: T1, ...)` that declares no `copy`
gets `def copy(f1: T1 = this.f1, ...): S = new S(f1, ...)`. A default that reads `this` is evaluated
on the receiver, so the call must name its receiver; a computed receiver is rejected. Inside any
method, a parameter shadows a field of the same name.

## 20. Macros (direct compiler)

The self-hosted compiler supports a subset of ?20.4. Design notes: `docs/macros-design.md`.

### 20.1 Declarative macros

`macro name { (pattern) => { body }; ... }` at top level defines a macro. Definitions are collected
before parsing, so a macro may be used anywhere in the program, including before its definition and
in files that import the defining module. Two definitions with the same name are an error.

A call `name!(...)`, `name![...]` or `name!{...}` tries the rules in order and expands the first whose
pattern matches the whole input. Metavariables `$x:kind` match one fragment (`ident`, `expr`, `ty`,
`pat`, `stmt`, `block`, `item`, `literal`, `tt`); `$( ... ) sep? op` repeats (`*`, `+`, `?`). In the
body, `$x` inserts the matched tokens (an `expr` of more than one token in parentheses), `$( ... )`
repeats once per match, `$$` is a literal `$`.

Where the call stands decides how the expansion is read:

- in an expression, the expansion is one expression (parenthesized);
- as a statement or at top level, it is any number of statements or declarations, unless the call
  is followed by an operator such as `.`, in which case it is an expression.

Nested expansion is limited to 128 levels (`--macro-depth=N`). `tess --expand file.t` prints the
program after expansion; identifiers written in a macro body show their expansion marks as `name'k`.

Built-ins: `stringify!(tokens)` (a string), `concat!(literals)` (a string), `line!()`, `column!()`
(position of the outermost call), `file!()`, `compile_error!("message")`, `ident_concat!(a, b, ...)`
(one identifier, with the hygiene of its first part), and `quote!(...)` (§20.3).

`stringify!` preserves the delimiters of character and regex literals.
For example, `stringify!('x')` returns the three characters `'x'`.
The `literal` matcher accepts a leading minus only on numeric literals.
A derive list uses comma-separated macro names, as in
`[@Derive(Serialize, Deserialize)]`.

`concat!` accepts an empty list or comma-separated literals with an optional
trailing comma. Only numeric literals may have a leading minus sign.

### 20.2 Hygiene

An identifier written in a macro body belongs to that expansion:

- a variable, parameter, loop variable, pattern variable or declaration it introduces is visible only
  to identifiers written in the same expansion; the caller cannot see it, and it never hides a
  caller's name;
- an identifier it uses without binding refers to a top-level name, never to a local of the caller;
  a caller local or parameter that would hide that name is renamed;
- a top-level function, class, struct, enum, interface or object declared by a macro body gets a
  name of its own per expansion; to export a declaration, take its name as `$name:ident` or build it
  with `ident_concat!`.

Identifiers that reach the expansion through the call's arguments keep the caller's meaning. Member
names (`a.f`, `a.m()`, named arguments, fields, methods, enum variants) are not hygienic. Parameters
of a function declared by a macro keep their names, so named arguments work.

### 20.3 Procedural macros

`import macro module;` (or `import macro "path.t";`) loads a module of procedural macros. The
module imports `std.macro` and marks functions:

```ts
[@Macro] def name(input: TokenStream): TokenStream                     // name!(...)
[@AttributeMacro] def name(args: TokenStream, item: TokenStream): TokenStream   // [@name(...)] item
[@DeriveMacro("Name")] def f(item: TokenStream): TokenStream          // [@Derive(Name)] item
```

An attribute macro's result replaces the attribute and the item; a derive macro's result is added
after the item. The compiler builds the module once with a child `tess --proc-macro-module` process,
caches the IR in `.tess-cache/` next to the main file (or `$CSEC_CACHE`), and runs it in-process with
the JIT. The cache key covers the module text, `std.macro` and the compiler binary, not other
modules the macro module imports.

`std.macro`: `TokenStream` with `len`, `kind(i)`, `text(i)`, `isIdent`, `isOp`, `slice`, `parts(sep)`,
`part(sep, i)` (split at top-level separators), `toString`, and builders `ident`, `callSiteIdent`,
`keyword`, `op`, `int`, `str`, `token(from, i)`, `append`, `code(source)`; `tokens()`,
`parseTokens(source)`; `error(message, at)` fails the expansion with a compile error at that token.
`quote!(tokens #x tokens)` builds a `TokenStream` from the written tokens with `#x` replaced by the
`TokenStream` `x`.

Identifiers a procedural macro creates are hygienic as in §20.2; identifiers copied from its input keep
their meaning; `callSiteIdent(name)` creates an identifier as if the caller had written it.

### 20.4 Typed expression macros

The [grammar](docs/grammar.md#21-macros) defines the available clauses.
The [syntax guide](docs/syntax.md#typed-expression-macros) shows how constant
queries interact with runtime evaluation.

Define a typed macro at file scope or load a file of definitions with
`import macro "typed.t";`. Each call uses parentheses and accepts positional
expressions. The parser preserves the call until the type checker has resolved
its arguments, including inner macro calls.

```tessera
typed macro requireInt(x) { require type(x) == Int; }
typed macro compatible(x, y) { require dim(x, 1) == dim(y, 0); }
typed macro twice(x): Int { yield x + x; }
typed macro convertValue(x) {
    when type(x) == Int yield 1.5;
    when type(x) == Double yield "ok";
}
typed macro knownValue(x): Int {
    when known(x) yield value(x);
    yield -1;
}
```

A validator checks each `require` and has type Unit. A type mismatch points to
the argument. `dim` indexes statically known Tensor axes from zero. A mismatch
reports both dimensions. Metadata is read-only. Runtime calls have unknown
values, even when the return type is known. `known` tests whether an Int or
Boolean value is available, including the result of `constexpr(expr)`.
Only use `value` on a known argument.

The first matching `yield` supplies one expression. A declared result must
match the expression type. Otherwise the expression determines the result
type. Arguments run once in caller order, even if the result ignores one or
uses it twice. A fresh local holds each input. For example,
`twice!(nextValue())` invokes `nextValue` once. A generated call can expand
another typed macro. The native compiler limits a generated expansion chain
to 16 levels and 128 generated AST nodes, including temporary declarations
and their enclosing block. Cycles and unresolved circular inference are errors.

If every yield returns the same parameter directly, its expected result type
also constrains that input. For example, given `typed macro pass(x) { yield x; }`,
`val a: Array[Int] = pass!(pass!([]));` infers the empty array's element type
from the annotation. Without the annotation the type checker reports
`TM_INFERENCE_CYCLE` at the call that depends on the unresolved argument.
The same rule applies to empty dictionaries and generic enum variants whose
payload does not determine all type arguments.

## 21. Absolute memory access

### 21.1 Region declarations

```ts
import std.memory;

unsafe region Status = std.memory.mmio(0x40001000, 4, ui32, ro);
unsafe region Buffer = std.memory.ram(0x20000000, 256, ui32, rw);

def status(): ui32 {
    unsafe access(Status) {
        return Status.read(0x40001000);
    }
}

def update(addr: ui64, value: ui32) {
    unsafe access(Buffer) {
        val p = Buffer.ptr(addr);
        p.writeVolatile(value);
    }
}
```

The words `region` and `access` are contextual after `unsafe`. A top-level
region is local to its declaring file. It requires a direct import of the
standard `std.memory` module and a fully qualified `std.memory.ram` or
`std.memory.mmio` constructor. These constructors occur only in declarations.
Their arguments are integer literals for the absolute base and byte count,
one of `ui8`, `ui16`, `ui32`, `ui64`, and a mode (`ro`, `wo` or `rw`).
A region cannot be shadowed, exported or introduced by macro expansion.

`--memory-map <file>` supplies the build's allowlist. Omitting it grants
no regions. The JSON object contains `version` (1), `target` (the exact
target triple) and a `regions` array. Each entry specifies `file` relative
to the map directory, `name`, `kind` (`mmio` or `ram`), `base` and `bytes`
as integer strings, `type` and `mode`. Reject unknown or duplicate fields,
paths resolving outside the map directory, duplicate entries and overlapping
ranges. The source declaration must match the grant for its canonical file
and region name in all respects except that `rw` may narrow to `ro` or `wo`.
The platform must already have mapped the range and must maintain it
throughout access. On a hosted system these are process virtual addresses.

### 21.2 Operations

`unsafe access(R) { ... }` opens an unsafe context and authorizes operations
on R within its lexical block. Ordinary `unsafe` blocks and functions alone
grant no region access. Access blocks cannot nest, suspend, or transfer
authority to callees or closures. Region operations are excluded from
compile-time evaluation, specifications, proofs and parallel or GPU execution.

| Operation on region R | Operation on its pointer p | Mode | Result |
|---|---|---|---|
| `R.read(a)`, `R.readVolatile(a)` | `p.read()`, `p.readVolatile()` | `ro`, `rw` | region type T |
| `R.write(a, v)`, `R.writeVolatile(a, v)` | `p.write(v)`, `p.writeVolatile(v)` | `wo`, `rw` | `Unit` |

`val p = R.ptr(a);` checks and converts an absolute integer address without
reading memory. Only the pointer operations above may use this immutable
binding in the block. Copying, escaping, pointer arithmetic, ordinary
dereference, and conversion to a borrow or `unsafe *T` are invalid. An
integer cannot be cast directly to `unsafe *T`. Ordinary member calls on
unrelated receivers retain their meaning.

RAM defaults to ordinary loads and stores. MMIO always uses volatile
accesses. The volatile forms force one access of the declared width in
native byte order. Writes take a value of T and never read the old value.
Volatile access does not imply atomicity, synchronization, a device barrier
or write completion. Unsupported MMIO widths are rejected.

### 21.3 Address validation

Let B be the base, L the length in bytes, W the byte width of T and M the
largest address of the target's default integral pointer type. Require
`0 < B <= M`, `W <= L <= M - B + 1` and B and L divisible by W.

An address is a nonnegative integer literal or a `ui32` or `ui64` expression.
Evaluate it once as A. Check `B <= A <= M` before narrowing or subtracting,
then require `A - B <= L - W` and `A % W == 0`. Reject invalid constants at
compile time. A dynamic failure traps before pointer conversion, access or
evaluation of the write value. On success evaluate that value once. Reusing
a checked pointer requires no further range check.

## 5. Self-hosted compiler support

The [CMake selfhost targets](selfhost/README.md) link the same compilation
library as the native driver. Native CLI modes, including `--repl`, and
`input output llvm` use that library. The limitations in this section apply
to the independent bootstrap built directly from `selfhost/src/compiler.csec`
or its generated aggregate.

The source compiler supports integer and Boolean constant evaluation and a
subset of typed expression macros. The prebuilt bootstrap IR is separate.
For the source compiler, put typed definitions first or start the file with
one relative `import macro "file.t";`. A procedural module can define
`[@Macro]` and `[@DeriveMacro("Name")]` functions that return a chain built
with `tokens()`. Supported operations include `code`, `append`, `ident`,
`keyword`, `op`, `str`, `int`, input slices and token queries such as `text`,
`len` and `parts`. See `tests/metaprogramming/T16b.t` and its module.
Use the direct compiler for general procedural control flow, mixed modules
and the full macro hygiene rules.

The self-hosted compiler (`selfhost/`, whose emitter lives in `src/native_runtime/*.inc`) implements:

- the standard-library search path (§1.1) — it shares the runtime's import resolver;
- `[@...]` attributes as their own top-level declarations, and `[@Intrinsic]` declarations,
  which emit no `declare` and enable the intrinsic lowering (§1.2);
- all `std.microthread` intrinsics and `threadStart`;
- `go`, `async`, and `await` (§3), including `async def` as a declaration modifier, with
  futures of `Int`, `Long`, `Boolean`, `Double`, and pointer-represented results;
- `text[i]` on String locals and parameters, and escaped `Char` literals (`'\n'`, `'\t'`, ...);
- the contract syntax of §12: `requires`/`ensures`/`invariant`/`decreases` clauses are accepted and
  dropped (verification is `tess --verify`), and `assert(c[, message])` is a run-time check;
- dictionaries (§10.2) with scalar keys and values (`Int`, `Long`, `Short`, `Byte`, `Double`,
  `Float`, `Boolean`, `Char`, `String`): literals, `val d: Dict<K, V> = {}`, `d[k]`,
  `d[k] = v`, `d[k] op= v`, `get`, `size`, `isEmpty`, `contains`, `remove`, `clear`, `Dict`
  parameters and return types, and local type inference from `d[k]`/`d.get(..)`/`d.size()`;
- sets (§10.3) of those scalar types: literals, `val s: Set<T> = {}`, `add`, `remove`, `discard`,
  `contains`, `size`, `isEmpty`, `clear`, and `Set` parameters;
- calls through `std.io`, `std.thread`, `std.process`, `std.pipe`, `std.shared`, `std.mail`,
  `std.math.natural`, `std.math.real`, and `std.symbolic`, which are ordinary functions
  over `external def` runtime entry points. `external def` declarations are emitted with
  their declared signature, and calls to them pass arguments of the declared types.

Narrower than the native compiler:

- `spawn`, `threadStart`, `go`, and `async` take **named functions** only; lambda
  literals are native-only.
- The value aggregates of §4 (`Complex`, `Rational`, `Quaternion`) and therefore
  `std.math.complex` are native-only, because the self-host has no aggregate value
  types. For the same reason `std.math.algebra` (§11) and `std.logic` (§13), whose values
  are structs, are native-only.
- The self-host does not type-check: the share-nothing and borrow rules of §2–§3 are
  enforced by the native compiler only.
- Set operators (`|`, `&`, `-`, `^`, comparisons, `in`), `for` over a set, and the set-algebra
  methods are native-only.
- Dictionary values that are lists or nested dictionaries, `for` over a dictionary, `k in d`,
  `keyAt`/`valueAt`/`copy`/`toString`, printing a dictionary, and calling a method on a
  dictionary read in one expression (`d[k].length()`; bind `d[k]` to a local first) are
  native-only.

`tests/run_selfhost_concurrency.ps1` runs every fixture in `tests/selfhost_concurrency`
through both compilers and requires the same exit code (42) from each.

## Partial types

A top-level `partial class` or `partial struct` contributes to one type in the
compilation unit formed by the entry file and its transitive imports.
Import each contributing file as usual. The compiler merges the declarations
before type checking. The word `partial` remains an identifier elsewhere.

```tessera
partial class Counter(value: Int) {}
partial class Counter {
    def score(): Int = value + 1
}

partial struct Pair {
    def total(): Int = left + right
}
partial struct Pair(left: Int, right: Int) {}
```

Every part must use `partial`, the same name and kind, a braced body and
the same template parameter list, if any. Put `template<typename T>`
before `partial`. External declarations cannot be partial. A single part
may specify the constructor, inheritance, implemented interfaces and fields.
The remaining parts contribute methods. Parts can occur in either order.
Method signatures must be unique across the type, regardless of parameter
names and return types. Existing rules for member access still apply.
