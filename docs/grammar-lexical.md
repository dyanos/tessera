# Lexical and ownership coverage

Paths are relative to [tests](../tests/). A bare `.t` filename below is in
[grammar/lexical](../tests/grammar/lexical/). The runner executes ordinary
fixtures, rejects `.error.t` and parses `.parse.t` without code generation.
The scope is the native driver and both CMake selfhost stages.

## Tokens and literals (section 1)

| Grammar production | Checks |
|---|---|
| `token`, `whitespace`, `comment`, `shebang` | `positive/01_declarations/015_comments_and_spacing.csec`, `positive/01_declarations/024_comments_block_nested.csec`, `names.t`, `block_unclosed.error.t` |
| `keyword`, `identifier`, `ascii-letter`, `digit`, `unicode-code-point` | `words.t` distinguishes all 53 reserved spellings from contextual words and `_` by matching macro fragments. `reserved.error.t` rejects a reserved binding. `names.t`, `math_names.t` and `positive/08_utf8/082_utf8_imports_and_members.csec` cover mixed scripts, four-byte code points and adjacent math operators. |
| `literal`, `int-lit`, `dec-int`, `hex`, `oct`, `bin` | `numbers.t`, `grammar/radix.t`, `positive/02_expressions/030_all_numeric_formats.csec`, `positive/02_expressions/060_nat_arbitrary_precision.csec`, `binary_empty.error.t`, `octal_empty.error.t`, `hex_empty.error.t`, `binary_digit.error.t`, `octal_digit.error.t`, `hex_tail.error.t` |
| `decimal-lit`, `exp-lit`, `float-lit` | `numbers.t`, `positive/14_language/213_double_literals.csec`, `decimal_exponent.error.t`, `signed_exponent.error.t`, `integer_exponent.error.t`, `member_after_number.parse.t` |
| `char-lit`, `string-lit`, `escape` | `positive/02_expressions/039_char_literals.csec`, `positive/02_expressions/029_string_escapes.csec`, `prefixes.t`, `raw_unclosed.error.t`, `text_unclosed.error.t`, `unicode_unclosed.error.t` |
| `interpolation`, `format-spec` | `positive/14_language/240_string_interpolation_format.csec` and `formats.t` exercise all format type letters, nested strings, signs, widths, precision, fill and alignment. |
| `regex-lit`, `bool-lit`, `null` | `prefixes.t` checks both raw prefixes in strings and patterns. `positive/02_expressions/020_numeric_literals.csec` uses both Boolean literals. `null.error.t` checks that the reserved word is rejected as an expression. |

## Operators (section 1.3)

| Grammar production | Checks |
|---|---|
| `operator`, `assignment`, `increment`, `arithmetic` | `positive/02_expressions/023_prefix_postfix_assignment.csec`, `positive/02_expressions/043_indexing_and_compound_assignment.csec`, `positive/14_language/239_sugar_syntax.csec`, `boundary.t` |
| `comparison`, `bitwise`, `logical` | `positive/02_expressions/022_comparison_logical_bitwise.csec`, `positive/02_expressions/032_all_bitwise_ops.csec`, `positive/14_language/214_symbolic_logical_operators.csec`, `boundary.t` |
| `pipeline`, `coalesce`, `?` | `positive/10_integration/206_pipeline_operator_execution.csec`, `positive/14_language/239_sugar_syntax.csec`, `positive/14_language/217_option_result_try.csec` |
| `punct`, `arrows`, `attribute-open`, `spec-block` | `numbers.t`, `prefixes.t`, `positive/14_language/220_escaping_closures.csec`, `positive/01_declarations/020_attribute_varieties.csec`, `verify/06_spec_blocks_and_recursion.csec` |
| `latex`, `misc` | `positive/07_math_latex/070_inline_math.csec`, `positive/07_math_latex/071_block_math_sum_prod.csec`, `derivative.t`, `derivative_order.error.t`, `boundary.t`. Macro stringification checks token boundaries for `<:`, `>:`, `<%`, `#` and `@` without assuming they are standalone expressions. |

## Ownership and parser exceptions (sections 6-8)

| Rule | Checks |
|---|---|
| `move`, `borrow`, `borrow/move` | `ownership.t`, `positive/02_expressions/044_ownership_operators.csec`, `positive/14_language/246_mutable_class_borrow.csec`, `semantic_negative/ownership_borrow_conflict.csec`, `semantic_negative/ownership_use_after_move.csec` |
| Statement and block terminators | `names.t` covers adjacent declarations without semicolons. `missing_operator_terminator.error.t` and `missing_group_terminator.error.t` require them in operator declarations and precedence groups. |
| Assignable nested fields, `this`, `super`, parameter shadowing | `targets.t`, `ownership.t`, `super_target.t`, `positive/10_integration/199_nested_struct_class_field_execution.csec` |
| Logical and power precedence, associativity, unary minus | `boundary.t` |
| Attributes, destructuring, `inline`, `unatomic` | `double_attribute.error.t`, `val_list.error.t`, `reserved.error.t`, `positive/01_declarations/025_unsafe_and_unatomic_blocks.csec` |
| Generated struct copy and receiver restrictions | `positive/14_language/239_sugar_syntax.csec`, `semantic_negative/struct_copy_unnamed_receiver.csec` |

The numeric member fixture checks token boundaries without requiring methods on
primitive integers. The `super` assignment fixture checks that a parent method sees the updated field. The
independent bootstrap lexer and its Unicode handling are outside this matrix.
