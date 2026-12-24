# Static struct fields

## Runtime metadata

Use `import macro std.reflect;` and `[@Derive(Reflect)]` on a concrete struct. For a struct named Entry the generated functions are EntryTypeName(), EntryParentName(), EntryFieldCount(), EntryConstructorCount(), EntryFieldName(i), EntryFieldType(i), EntryFieldIndex(name), EntryFieldIsMutable(i) and EntryFieldHasDefault(i). Indices and names may come from runtime input. Invalid indices return empty strings or false. Unknown names return -1. Inferred fields have an empty type name. Only directly declared fields are listed.

See the [runtime test](../tests/macros/positive/reflect_runtime.t) and [serialization guide](api/std.serde.md). There is no global type registry or dynamic method invocation.

## Derive API

A procedural derive macro imported with `import macro` can query its annotated struct during parsing. The example in [reflect.t](../tests/macros/modules/reflect.t) emits a validator that reports the first negative Int field. Its [caller](../tests/macros/positive/reflect.t) uses existing derive syntax.

```tessera
import macro "../modules/reflect.t";

[@Derive(Validate)]
struct Size(width: Int, label: String, height: Int) {}

def main(): Int {
    if (SizeValidate(new Size(-1, "both", -2)) != "width") { return 1; }
    return 0;
}
```

In the derive function, `item.fieldCount()` counts constructor parameters first, followed by body val and var declarations in source order. Methods are excluded. `item.fieldName(i)` returns the source name at zero-based index i. `item.fieldType(i)` returns the compiler's display string for the declared type before inference and template specialization. This is a diagnostic name, so exact source spelling and a unique encoding of compound types are not guaranteed. An inferred body field has a name, but querying its type fails. Out-of-range indices fail during expansion.

Only the original item stream passed to a derive on a concrete, non-external struct carries field data. A class, template wrapper, arbitrary token stream or slice has no field data and querying it fails. The author opts in at the declaration site. There is no lookup of imported types by name. Struct fields currently have no individual visibility modifiers. Generated accesses undergo ordinary name and type checks.

The native compiler runs the macro host before emitting the caller. The generated program contains ordinary functions and needs no runtime field table. This API requires the procedural macro host. No self-hosted or standalone interpreter API is provided.
