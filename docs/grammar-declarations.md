# Declaration and type grammar checks

This index maps [declarations](grammar.md#2-program-and-declarations) and
[types](grammar.md#3-types) to examples. Bare filenames refer to
[`tests/grammar/declarations`](../tests/grammar/declarations). Paths starting
with a numbered directory refer to [`tests/positive`](../tests/positive).
The `.error.t` files must fail without emitting IR. The other new files
must return zero. Examples in the existing suites retain their own exit codes.

## Declarations

| Production | Evidence |
| --- | --- |
| `program`, `top-item` | `top_level.t` includes an empty statement and globals. `entry_array.t` checks the array entry point. `visibility.t` exercises both file-level modifiers. |
| `modifiers` | `async_unsafe.t`, `objects.t`, `01_declarations/012_constexpr_top_level.csec`, `01_declarations/011_external_symbols.csec` |
| `region-decl`, `region-width`, `region-mode`, `unsafe-stmt` | `region_without_grant.error.t` requires a build grant. [Absolute memory tests](../tests/absolute_memory.py) supply matching and mismatched maps to both drivers. |
| `precedence-decl`, `group-field` | `none_group.t` uses a list of higher precedences and a lower precedence. `10_integration/121_global_operators.csec` adds left and right associativity. `group_duplicate.error.t` rejects duplicate associativity. |
| `operator-decl`, `symbol`, `operator-char` | `none_group.t` uses adjacent ASCII tokens and U+2A01. `10_integration/121_global_operators.csec` uses U+2295 and U+2297, prefix, postfix and infix operators. |
| `import`, `dotted-name` | `aliased_module.t` calls a quoted relative import and a dotted library import by alias. `visibility_private.error.t` attempts to call a private function. |
| `attribute`, `attr-expr` | `attribute_args.t`, `01_declarations/020_attribute_varieties.csec`. The `attribute_*.error.t` fixtures cover missing closing brackets, literal names, an empty attribute and repeated attributes. |
| `function`, `function-rest`, `fn-body` | `entry_array.t` combines inferred Unit, expression and block bodies. `type_names.t` declares bodyless external functions. |
| `contract`, `extra`, `cost-sum`, `cost-product`, `cost-atom` | `metadata.t` mixes labeled requires and ensures, decreases, a local specification function, a top-level lemma, all four metadata clauses and both empty and populated effect sets. `metadata_*.error.t` and `contract_extra.error.t` exercise negative cases. |
| `fn-name`, `member-name`, `method` | `10_integration/209_struct_operator_overloads_execution.csec` uses a keyword as a method name. `10_integration/119_operator_overloading_and_overriding.csec` overrides overloaded operators. |
| `params`, `param` | `14_language/225_defaults_in_templates_fields_interfaces.csec` uses named and default arguments in templates, methods and interfaces. |
| `class`, `struct`, `ctor`, `ctor-field` | `14_language/243_property_mutability.csec`, `14_language/244_partial_types.csec`, `template_partial.t`, `objects.t` |
| `struct-base`, `parent-arg`, `implements` | `qualified_base.t` extends qualified class and struct names. `14_language/241_struct_inheritance.csec` uses named, forwarded and defaulted fields. `14_language/223_template_bounds.csec` implements two interfaces. |
| `object` | `objects.t` covers a bare expression and a block. `01_declarations/019_object_expression_form.csec` covers an equals sign followed by a block. `01_declarations/011_external_symbols.csec` declares an external object. |
| `class-body`, `member`, `field` | `macro_member.t`, `14_language/251_nested_types.csec`, `14_language/252_deferred_val.csec` cover generated methods, nested types and typed immutable fields that become constructor parameters. |
| Inherited fields and overrides | `super_fields.t` compares reads through `this` and `super` after direct and compound writes. `super_methods.t` selects parent overloads on the current receiver. `super_readonly.error.t` and `super_child_only.error.t` reject writes to immutable and child-only fields. |
| Inherited storage | `parent_layout.t` exercises three generations of fields, parent methods and mutations with extra constructor parameters. `parent_scalar_slot.t` checks zero initialization of an omitted integer slot. `parent_slot_type.error.t` and `parent_slot_missing.error.t` reject incompatible positional types and missing references. `super_slot_position.error.t` rejects direct access to a constructor field forwarded at a different position. |
| `template-decl`, `tparam`, `int-type` | `template_forms.t`, `06_templates/067_non_type_params_varied.csec`, `14_language/223_template_bounds.csec` use both type introducers, interface bounds and integer and boolean non-type parameters. `template_bad_non_type.error.t` rejects Float parameters. |
| `fixed-int` | `type_names.t` covers all signed and unsigned widths in signatures. `14_language/254_fixed_integers.csec` exercises literals, arithmetic, shifts and conversions. |
| `enum-decl`, `variant`, `interface-decl` | `enum_forms.t` mixes explicit and implicit type parameters and optional variant separators. `interface.t` calls an interface default on an enum. `metadata_bodyless.error.t` rejects metadata on a signature without a body. |

## Types

| Production | Evidence |
| --- | --- |
| `type`, `type-primary`, `fn-type` | `grouped_types.t` passes a function and uses grouped parameter, return and optional types. `14_language/245_option_shorthand.csec` mixes postfix and generic Option spellings. |
| `borrow-type`, `box-type`, `pointer-type` | `02_expressions/044_ownership_operators.csec` covers immutable and mutable borrows and box moves. `01_declarations/025_unsafe_and_unatomic_blocks.csec` dereferences an unsafe pointer. |
| `tuple-type` | `10_integration/192_multiple_return_execution.csec` returns three values. |
| `applied-type`, `generic-args` | `14_language/216_enum_payload_patterns.csec` exercises nested closing angles. `entry_array.t` and `array_arity.error.t` test the one-argument bracket form. |
| `type-arg`, `tensor-dim` | `generic_args.t` declares an external signature with radix, floating, exponential and Boolean literals and grouped borrow, box and pointer types. `tests/semantic_positive/tensor_shape_shared_dimension.csec` checks symbolic dimensions. |
| `type-name` | `type_names.t` declares signatures for the built-in names. `qualified_base.t` and `qualified_missing.error.t` cover qualified names and a missing component. |

The parser accepts a wider range of generic arguments than the set of non-type
template parameter kinds. Uncalled external signatures check declaration
acceptance and IR generation. They do not test linking against a foreign
implementation or instantiating a template with every literal.
