# Tessera standard library API

Choose a module below and import it by name, for example `import std.json`.
Each page links to its implementation in [lib/std](../../lib/std) and includes a usage example.
See [imports](../syntax.md#standard-library) for search paths and aliases.

Read signatures as `name(parameter: Type): ReturnType`. Under a type heading,
call methods on an instance, for example `doc.getString("name")`. Repeated names
show overloads. Runtime bridge declarations such as `csec_*` are omitted.
The [syntax guide](../syntax.md) covers compiler built-ins.

## Files, data and terminal

| Module | Use it to |
| --- | --- |
| [std.io](std.io.md) | Read binary chunks or map files into memory. |
| [std.binary](std.binary.md) | Read and write versioned or headerless binary streams. |
| [std.serde](std.serde.md) | Derive JSON and binary codecs for structs and enums. |
| [std.reflect](../reflection.md) | Generate runtime field metadata for a struct. |
| [std.json](std.json.md) | Parse, query and edit JSON by path. |
| [std.dataframe](std.dataframe.md) | Read Parquet and NumPy data, build expressions and run eager or lazy queries. |
| [std.tui](std.tui.md) | Compose ANSI terminal controls, menus and progress bars. |

## Networking and clients

| Module | Use it to |
| --- | --- |
| [std.net](std.net.md) | Connect, listen and exchange text over TCP. |
| [std.http](std.http.md) | Send HTTP requests, stream events and process URLs or HTML. |
| [std.openai](std.openai.md) | Build conversations and read completions, tool calls and embeddings. |

## Concurrency and processes

| Module | Use it to |
| --- | --- |
| [std.microthread](std.microthread.md) | Schedule lightweight tasks and exchange messages by process ID. |
| [std.thread](std.thread.md) | Start OS threads and coordinate with channels, mutexes and atomics. |
| [std.process](std.process.md) | Launch programs, capture output and wait for exit. |
| [std.pipe](std.pipe.md) | Exchange data through pipes. |
| [std.shared](std.shared.md) | Share memory between workers and processes. |
| [std.mail](std.mail.md) | Send messages through named mailboxes. |

## Mathematics and logic

| Module | Use it to |
| --- | --- |
| [std.math.constants](std.math.constants.md) | Use mathematical constants in math expressions. |
| [std.math.natural](std.math.natural.md) | Compute with arbitrary-precision natural numbers. |
| [std.math.real](std.math.real.md) | Evaluate real-valued mathematical functions. |
| [std.math.complex](std.math.complex.md) | Construct and manipulate complex numbers. |
| [std.math.algebra](std.math.algebra.md) | Compute in rings and fields. |
| [std.math.arithmetic_tensor](std.math.arithmetic_tensor.md) | Measure two-site integer tensors, tensor products and direct sums. |
| [std.math.valuation and std.math.arithmetic_derivative](std.math.arithmetic_tensor.md#multiplicity-and-arithmetic-derivative) | Count prime multiplicities and differentiate products of known primes. |
| [std.random](std.random.md) | Draw random samples with shared or seeded generators. |
| [std.autodiff](std.autodiff.md) | Differentiate computations and read gradients. |
| [std.symbolic](std.symbolic.md) | Parse and transform symbolic expressions. |
| [std.logic](std.logic.md) | Build formulas and work with proofs. |

## Compiler extensions

| Module | Use it to |
| --- | --- |
| [std.macro](std.macro.md) | Inspect and build token streams in procedural macros. |
