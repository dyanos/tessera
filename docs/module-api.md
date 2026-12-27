# File-scoped functions

Place the visibility word, `def` and name on the same line at file scope.
For example, in `a.t` write

```tessera
private def hidden(): Int { return 20; }
public def answer(): Int { return hidden() + 1; }
```

In a sibling file write

```tessera
import "a.t" = a;
def main(): Int { return a.answer() - 21; }
```

Inside the defining file both functions use ordinary names. In another file only
`a.answer` is exported. A bare import does not introduce either marked name.
Two files can expose the same name through separate aliases. Overloads in one
file must agree on visibility. Leave the entry point `main` unmarked.

The compiler and the self-host runtime expand these names before parsing, using
the canonical file path to distinguish declarations. A `std.*` module found
through a library root uses a prefix based on its library-relative path,
so relocating the library leaves the generated symbol unchanged. Direct
file inputs and project files with the same name keep their own paths.
The prefix `__tess_module_` is reserved. This is a source-level rule for ordinary top-level functions.
Keep marked names distinct from other identifiers within the defining file,
including fields and parameters, because expansion precedes lexical scope resolution.
Write alias accesses without spaces around the dot. Macro-generated declarations,
external symbols and type declarations do not participate in this mechanism.
Unmarked functions retain their textual import behavior, including bare calls.

The runnable two-module example is in
[`22_module_api.csec`](../tests/stdlib/positive/22_module_api.csec).
