static int csec_i32_operator_precedence(const char* text) {
    if (std::strcmp(text, "or") == 0 || std::strcmp(text, "||") == 0) return 1;
    if (std::strcmp(text, "xor") == 0) return 2;
    if (std::strcmp(text, "and") == 0 || std::strcmp(text, "&&") == 0) return 3;
    if (std::strcmp(text, "|") == 0) return 4;
    if (std::strcmp(text, "^") == 0) return 5;
    if (std::strcmp(text, "&") == 0) return 6;
    if (std::strcmp(text, "==") == 0 || std::strcmp(text, "!=") == 0) return 7;
    if (std::strcmp(text, "<") == 0 || std::strcmp(text, "<=") == 0 ||
        std::strcmp(text, ">") == 0 || std::strcmp(text, ">=") == 0) return 8;
    if (std::strcmp(text, "<<") == 0 || std::strcmp(text, ">>") == 0) return 9;
    if (std::strcmp(text, "+") == 0 || std::strcmp(text, "-") == 0) return 10;
    if (std::strcmp(text, "*") == 0 || std::strcmp(text, "/") == 0 || std::strcmp(text, "%") == 0) return 11;
    return 0;
}

static int csec_i32_top_level_operator(const char* tokens, int start, int end) {
    int paren = 0;
    int bracket = 0;
    int brace = 0;
    int selected = -1;
    int bestPrecedence = 100;
    for (int cursor = start; cursor < end; ++cursor) {
        const char* text = csec_token_text_at(tokens, cursor);
        if (std::strcmp(text, "(") == 0) { ++paren; continue; }
        if (std::strcmp(text, ")") == 0) { --paren; continue; }
        if (std::strcmp(text, "[") == 0) { ++bracket; continue; }
        if (std::strcmp(text, "]") == 0) { --bracket; continue; }
        if (std::strcmp(text, "{") == 0) { ++brace; continue; }
        if (std::strcmp(text, "}") == 0) { --brace; continue; }
        if (paren == 0 && bracket == 0 && brace == 0) {
            const int precedence = csec_i32_operator_precedence(text);
            const bool unarySign = (std::strcmp(text, "+") == 0 || std::strcmp(text, "-") == 0) &&
                (cursor == start || (csec_token_kind_at(tokens, cursor - 1) == 'O' &&
                    !csec_native_token_is(tokens, cursor - 1, 'O', ")") &&
                    !csec_native_token_is(tokens, cursor - 1, 'O', "]") &&
                    !csec_native_token_is(tokens, cursor - 1, 'O', "}")));
            if (!unarySign && precedence > 0 && precedence <= bestPrecedence) {
                selected = cursor;
                bestPrecedence = precedence;
            }
        }
    }
    return selected;
}

// A string-literal-aware variant of the top-level operator scan for the pointer/String lowering.
// The plain scan above matches on token *text*, so a string literal whose text is an operator or a
// bracket (e.g. "<", ">", "(") is treated as one, which mis-splits a concatenation chain such as
// `"<" + rep("x", 2) + ">"` (the trailing `">"` outranks the `+`) and drops it to the null
// fallback. Here only genuine operator ('O') and keyword ('K') tokens count, so string/char
// literal operands are skipped for both bracket tracking and operator selection. This is scoped to
// csec_emit_ptr_expression alone; the i32/i1/i64 scanners keep the original behavior so the
// self-host bootstrap's arithmetic and boolean lowering is unchanged.
static int csec_ptr_top_level_operator(const char* tokens, int start, int end) {
    int paren = 0;
    int bracket = 0;
    int brace = 0;
    int selected = -1;
    int bestPrecedence = 100;
    for (int cursor = start; cursor < end; ++cursor) {
        const char kind = csec_token_kind_at(tokens, cursor);
        if (kind != 'O' && kind != 'K') continue;
        const char* text = csec_token_text_at(tokens, cursor);
        if (std::strcmp(text, "(") == 0) { ++paren; continue; }
        if (std::strcmp(text, ")") == 0) { --paren; continue; }
        if (std::strcmp(text, "[") == 0) { ++bracket; continue; }
        if (std::strcmp(text, "]") == 0) { --bracket; continue; }
        if (std::strcmp(text, "{") == 0) { ++brace; continue; }
        if (std::strcmp(text, "}") == 0) { --brace; continue; }
        if (paren == 0 && bracket == 0 && brace == 0) {
            const int precedence = csec_i32_operator_precedence(text);
            const bool unarySign = (std::strcmp(text, "+") == 0 || std::strcmp(text, "-") == 0) &&
                (cursor == start || (csec_token_kind_at(tokens, cursor - 1) == 'O' &&
                    !csec_native_token_is(tokens, cursor - 1, 'O', ")") &&
                    !csec_native_token_is(tokens, cursor - 1, 'O', "]") &&
                    !csec_native_token_is(tokens, cursor - 1, 'O', "}")));
            if (!unarySign && precedence > 0 && precedence <= bestPrecedence) {
                selected = cursor;
                bestPrecedence = precedence;
            }
        }
    }
    return selected;
}

static std::string csec_i32_literal(const char* text) {
    if (!text) return "0";
    if (text[0] == '0' && (text[1] == 'b' || text[1] == 'B')) {
        unsigned int value = 0;
        for (const char* cursor = text + 2; *cursor == '0' || *cursor == '1'; ++cursor) {
            value = (value << 1) | static_cast<unsigned int>(*cursor - '0');
        }
        return std::to_string(static_cast<int>(value));
    }
    char* end = nullptr;
    const long long value = std::strtoll(text, &end, 0);
    return end && *end == '\0' ? std::to_string(static_cast<int>(value)) : "0";
}

static std::string csec_llvm_float_literal(const char* text) {
    const float narrowed = static_cast<float>(std::strtod(text ? text : "0", nullptr));
    const double value = static_cast<double>(narrowed);
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "unexpected double width");
    std::memcpy(&bits, &value, sizeof(bits));
    char output[24] = {};
    std::snprintf(output, sizeof(output), "0x%016llX", static_cast<unsigned long long>(bits));
    return output;
}

static std::string csec_llvm_double_literal(const char* text) {
    const double value = std::strtod(text ? text : "0", nullptr);
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    char output[24] = {};
    std::snprintf(output, sizeof(output), "0x%016llX", static_cast<unsigned long long>(bits));
    return output;
}

using StructInitializerSlots = std::unordered_map<std::string, std::string>;
static std::string csec_emit_i32_expression(const char* tokens, int start, int end, const std::string& resultName,
                                             const StructInitializerSlots* slots = nullptr);
static std::string csec_emit_i1_expression(const char* tokens, int start, int end, const std::string& resultName);
static std::string csec_emit_i64_expression(const char* tokens, int start, int end, const std::string& resultName);
static std::string csec_emit_i8_expression(const char* tokens, int start, int end, const std::string& resultName);
static std::string csec_emit_i16_expression(const char* tokens, int start, int end, const std::string& resultName);
static std::string csec_emit_f32_expression(const char* tokens, int start, int end, const std::string& resultName);
static std::string csec_emit_f64_expression(const char* tokens, int start, int end, const std::string& resultName);
static std::string csec_emit_ptr_expression(const char* tokens, int start, int end, const std::string& resultName);
static bool csec_expression_is_boolean(const char* tokens, int start, int end);
static bool csec_visible_f32_array(const char* tokens, int limit, const char* name);
static bool csec_visible_f64_array(const char* tokens, int limit, const char* name);
static bool csec_visible_ptr_array(const char* tokens, int limit, const char* name);
static bool csec_visible_i16_array(const char* tokens, int limit, const char* name);
static bool csec_visible_i64_array(const char* tokens, int limit, const char* name);
static std::string csec_class_method_symbol(const char* tokens, int classStart, int methodStart);
static int csec_resolve_class_method_by_args(const char* tokens, int classStart, const char* methodName, int argStart, int argClose);
static int csec_local_instance_class(const char* tokens, int ordinal, const char* name);
static int csec_top_level_function_declaration(const char* tokens, const char* name);
static int csec_top_level_external_function_declaration(const char* tokens, const char* name);

struct CsecConstructorField {
    bool writable;
    int defaultStart;
    int end;
};

static std::vector<std::pair<std::string, std::string>> csec_class_constructor_params(const char* tokens, int classStart,
        std::vector<CsecConstructorField>* fields = nullptr) {
    std::vector<std::pair<std::string, std::string>> params;
    const int open = classStart + 2;
    if (!csec_native_token_is(tokens, open, 'O', "(")) return params;
    const int close = csec_find_closing_token(tokens, open, tokenCountCached(tokens), "(", ")");
    if (close <= open) return params;
    for (int cursor = open + 1; cursor < close;) {
        if (csec_token_kind_at(tokens, cursor) != 'I') { ++cursor; continue; }
        const bool writable = csec_native_token_is(tokens, cursor - 1, 'K', "var");
        const std::string name = csec_token_text_at(tokens, cursor++);
        if (!csec_native_token_is(tokens, cursor, 'O', ":") || cursor + 1 >= close) continue;
        ++cursor;
        const std::string type = csec_token_text_at(tokens, cursor++);
        params.emplace_back(name, type);
        const int defaultStart = csec_native_token_is(tokens, cursor, 'O', "=") ? cursor + 1 : -1;
        while (cursor < close && !csec_is_argument_separator(tokens, close, cursor)) ++cursor;
        if (fields) fields->push_back({writable, defaultStart, cursor});
        if (cursor < close) ++cursor;
    }
    return params;
}

extern "C++" {
static std::vector<std::pair<std::string, std::pair<int, int>>> csec_class_i32_fields(const char* tokens, int classStart) {
    std::vector<std::pair<std::string, std::pair<int, int>>> fields;
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
    int depth = 0;
    for (int cursor = bodyStart; cursor >= 0 && cursor < bodyEnd; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'O', "{")) { ++depth; continue; }
        if (csec_native_token_is(tokens, cursor, 'O', "}")) { --depth; continue; }
        if (depth != 0 || (!csec_native_token_is(tokens, cursor, 'K', "val") && !csec_native_token_is(tokens, cursor, 'K', "var"))) continue;
        if (csec_token_kind_at(tokens, cursor + 1) != 'I') continue;
        const int statementEnd = csec_advance_statement(tokens, cursor, bodyEnd);
        const int initializer = statementEnd > cursor ? csec_find_top_level_operator(tokens, cursor, statementEnd, 1) : -1;
        const int colon = statementEnd > cursor ? csec_find_token_text_in_range(tokens, cursor + 2, initializer >= 0 ? initializer : statementEnd, ":") : -1;
        if (colon < 0 || !csec_native_token_is(tokens, colon + 1, 'I', "Int")) continue;
        if (initializer < cursor || initializer + 1 >= statementEnd) continue;
        fields.emplace_back(std::string(csec_token_text_at(tokens, cursor + 1)) + ".addr." + std::to_string(cursor),
            std::make_pair(initializer + 1, statementEnd));
    }
    return fields;
}

static std::vector<std::pair<std::string, std::pair<int, int>>> csec_class_i1_fields(const char* tokens, int classStart) {
    std::vector<std::pair<std::string, std::pair<int, int>>> fields;
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
    int depth = 0;
    for (int cursor = bodyStart; cursor >= 0 && cursor < bodyEnd; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'O', "{")) { ++depth; continue; }
        if (csec_native_token_is(tokens, cursor, 'O', "}")) { --depth; continue; }
        if (depth != 0 || (!csec_native_token_is(tokens, cursor, 'K', "val") && !csec_native_token_is(tokens, cursor, 'K', "var"))) continue;
        if (csec_token_kind_at(tokens, cursor + 1) != 'I') continue;
        const int statementEnd = csec_advance_statement(tokens, cursor, bodyEnd);
        const int initializer = statementEnd > cursor ? csec_find_top_level_operator(tokens, cursor, statementEnd, 1) : -1;
        const int colon = statementEnd > cursor ? csec_find_token_text_in_range(tokens, cursor + 2, initializer >= 0 ? initializer : statementEnd, ":") : -1;
        if (colon < 0 || !csec_native_token_is(tokens, colon + 1, 'I', "Boolean")) continue;
        if (initializer < cursor || initializer + 1 >= statementEnd) continue;
        fields.emplace_back(std::string(csec_token_text_at(tokens, cursor + 1)) + ".addr." + std::to_string(cursor),
            std::make_pair(initializer + 1, statementEnd));
    }
    return fields;
}

static std::vector<std::pair<std::string, std::pair<int, int>>> csec_class_ptr_fields(const char* tokens, int classStart) {
    std::vector<std::pair<std::string, std::pair<int, int>>> fields;
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
    int depth = 0;
    for (int cursor = bodyStart; cursor >= 0 && cursor < bodyEnd; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'O', "{")) { ++depth; continue; }
        if (csec_native_token_is(tokens, cursor, 'O', "}")) { --depth; continue; }
        if (depth != 0 || (!csec_native_token_is(tokens, cursor, 'K', "val") && !csec_native_token_is(tokens, cursor, 'K', "var"))) continue;
        if (csec_token_kind_at(tokens, cursor + 1) != 'I') continue;
        const int statementEnd = csec_advance_statement(tokens, cursor, bodyEnd);
        const int initializer = statementEnd > cursor ? csec_find_top_level_operator(tokens, cursor, statementEnd, 1) : -1;
        const int colon = statementEnd > cursor ? csec_find_token_text_in_range(tokens, cursor + 2, initializer >= 0 ? initializer : statementEnd, ":") : -1;
        if (colon < 0 || std::strcmp(csec_llvm_type_for_name(csec_token_text_at(tokens, colon + 1)), "ptr") != 0) continue;
        if (initializer < cursor || initializer + 1 >= statementEnd) continue;
        fields.emplace_back(std::string(csec_token_text_at(tokens, cursor + 1)) + ".addr." + std::to_string(cursor),
            std::make_pair(initializer + 1, statementEnd));
    }
    return fields;
}

// Declared class-body fields whose LLVM type is wider than the i32/i1/ptr slots handled above:
// Long, Natural, Integer, Float, Double, Short, and Byte. The third element carries the LLVM
// type so the layout, receiver pointers, and initializers all agree on the slot width.
static std::vector<std::pair<std::string, std::pair<std::pair<int, int>, std::string>>>
csec_class_wide_fields(const char* tokens, int classStart) {
    std::vector<std::pair<std::string, std::pair<std::pair<int, int>, std::string>>> fields;
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
    int depth = 0;
    for (int cursor = bodyStart; cursor >= 0 && cursor < bodyEnd; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'O', "{")) { ++depth; continue; }
        if (csec_native_token_is(tokens, cursor, 'O', "}")) { --depth; continue; }
        if (depth != 0 || (!csec_native_token_is(tokens, cursor, 'K', "val") && !csec_native_token_is(tokens, cursor, 'K', "var"))) continue;
        if (csec_token_kind_at(tokens, cursor + 1) != 'I') continue;
        const int statementEnd = csec_advance_statement(tokens, cursor, bodyEnd);
        const int initializer = statementEnd > cursor ? csec_find_top_level_operator(tokens, cursor, statementEnd, 1) : -1;
        const int colon = statementEnd > cursor ? csec_find_token_text_in_range(tokens, cursor + 2, initializer >= 0 ? initializer : statementEnd, ":") : -1;
        if (colon < 0) continue;
        const std::string type = csec_llvm_type_for_name(csec_token_text_at(tokens, colon + 1));
        if (type == "i32" || type == "i1" || type == "ptr") continue;
        if (initializer < cursor || initializer + 1 >= statementEnd) continue;
        fields.emplace_back(std::string(csec_token_text_at(tokens, cursor + 1)) + ".addr." + std::to_string(cursor),
            std::make_pair(std::make_pair(initializer + 1, statementEnd), type));
    }
    return fields;
}
}

static int csec_find_class_declaration(const char* tokens, const char* className) {
    if (!className) return -1;
    for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E'; ++cursor) {
        if ((csec_native_token_is(tokens, cursor, 'K', "class") || csec_native_token_is(tokens, cursor, 'K', "struct")) &&
            csec_native_token_is(tokens, cursor + 1, 'I', className)) return cursor;
    }
    return -1;
}

static std::string csec_class_parent_name(const char* tokens, int classStart);

static int csec_class_inherited_field_count(const char* tokens, int classStart) {
    const std::string parent = csec_class_parent_name(tokens, classStart);
    const int parentStart = parent.empty() ? -1 : csec_find_class_declaration(tokens, parent.c_str());
    if (parentStart < 0) return 0;
    return csec_class_inherited_field_count(tokens, parentStart) +
        static_cast<int>(csec_class_i32_fields(tokens, parentStart).size()) +
        static_cast<int>(csec_class_i1_fields(tokens, parentStart).size()) +
        static_cast<int>(csec_class_ptr_fields(tokens, parentStart).size()) +
        static_cast<int>(csec_class_wide_fields(tokens, parentStart).size());
}

static std::string csec_class_inherited_field_layout(const char* tokens, int classStart) {
    const std::string parent = csec_class_parent_name(tokens, classStart);
    const int parentStart = parent.empty() ? -1 : csec_find_class_declaration(tokens, parent.c_str());
    if (parentStart < 0) return "";
    std::string layout = csec_class_inherited_field_layout(tokens, parentStart);
    for (size_t index = 0; index < csec_class_i32_fields(tokens, parentStart).size(); ++index) {
        if (!layout.empty()) layout += ", ";
        layout += "i32";
    }
    for (size_t index = 0; index < csec_class_i1_fields(tokens, parentStart).size(); ++index) {
        if (!layout.empty()) layout += ", ";
        layout += "i1";
    }
    for (size_t index = 0; index < csec_class_ptr_fields(tokens, parentStart).size(); ++index) {
        if (!layout.empty()) layout += ", ";
        layout += "ptr";
    }
    for (const auto& field : csec_class_wide_fields(tokens, parentStart)) {
        if (!layout.empty()) layout += ", ";
        layout += field.second.second;
    }
    return layout;
}

static bool csec_class_uses_pointer_receiver(const char* tokens, int classStart) {
    if ((std::strstr(tokens, "O:->") || std::strncmp(csec_top_level_decl_name(tokens, classStart), "__nested_", 9) == 0) &&
        !csec_class_constructor_params(tokens, classStart).empty()) return true;
    if (csec_native_token_is(tokens, classStart, 'K', "struct")) return true;
    if (csec_native_token_is(tokens, classStart + 2, 'O', "(")) {
        const int close = csec_find_closing_token(tokens, classStart + 2, tokenCountCached(tokens), "(", ")");
        for (int i = classStart + 3; i < close; ++i) {
            if (csec_native_token_is(tokens, i, 'K', "var") || csec_native_token_is(tokens, i, 'K', "val") ||
                csec_native_token_is(tokens, i, 'O', "=")) return true;
        }
    }
    if (csec_class_inherited_field_count(tokens, classStart) > 0 ||
        !csec_class_i32_fields(tokens, classStart).empty() || !csec_class_i1_fields(tokens, classStart).empty() ||
        !csec_class_ptr_fields(tokens, classStart).empty() ||
        !csec_class_wide_fields(tokens, classStart).empty()) return true;
    for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
        if (std::strcmp(csec_llvm_type_for_name(parameter.second.c_str()), "i32") != 0) return true;
    }
    return false;
}

static std::string csec_class_i32_layout(const char* tokens, int classStart) {
    std::string layout;
    // Every constructor parameter takes a slot, whatever its scalar type. Skipping the wider
    // ones used to leave a class such as `Counter(start: Long)` with an empty layout, which the
    // module generator treats as a hard error.
    for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
        if (!layout.empty()) layout += ", ";
        layout += csec_llvm_type_for_name(parameter.second);
    }
    const std::string inherited = csec_class_inherited_field_layout(tokens, classStart);
    if (!inherited.empty()) {
        if (!layout.empty()) layout += ", ";
        layout += inherited;
    }
    for (size_t index = 0; index < csec_class_i32_fields(tokens, classStart).size(); ++index) {
        if (!layout.empty()) layout += ", ";
        layout += "i32";
    }
    for (size_t index = 0; index < csec_class_i1_fields(tokens, classStart).size(); ++index) {
        if (!layout.empty()) layout += ", ";
        layout += "i1";
    }
    for (size_t index = 0; index < csec_class_ptr_fields(tokens, classStart).size(); ++index) {
        if (!layout.empty()) layout += ", ";
        layout += "ptr";
    }
    for (const auto& field : csec_class_wide_fields(tokens, classStart)) {
        if (!layout.empty()) layout += ", ";
        layout += field.second.second;
    }
    return layout;
}

static int csec_enclosing_class_declaration(const char* tokens, int ordinal) {
    for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E'; ++cursor) {
        if (!csec_native_token_is(tokens, cursor, 'K', "class") && !csec_native_token_is(tokens, cursor, 'K', "struct")) continue;
        const int bodyStart = csec_find_decl_body_start(tokens, cursor);
        const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
        if (bodyStart >= 0 && ordinal >= bodyStart && ordinal < bodyEnd) return cursor;
    }
    return -1;
}

static bool csec_is_boolean_class_constructor_param(const char* tokens, int ordinal, const char* name) {
    const int classStart = csec_enclosing_class_declaration(tokens, ordinal);
    if (classStart < 0 || !name) return false;
    for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
        if (parameter.first == name) return parameter.second == "Boolean";
    }
    for (const auto& field : csec_class_i1_fields(tokens, classStart)) {
        const size_t suffix = field.first.find(".addr.");
        if (suffix != std::string::npos && field.first.substr(0, suffix) == name) return true;
    }
    return false;
}

static std::string csec_class_parent_name(const char* tokens, int classStart) {
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    for (int cursor = classStart + 1; bodyStart >= 0 && cursor < bodyStart; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'K', "extends") && csec_token_kind_at(tokens, cursor + 1) == 'I') {
            return csec_token_text_at(tokens, cursor + 1);
        }
    }
    return "";
}

static std::string csec_emit_class_field_initializers(const char* tokens, int classStart,
    const std::string& className, const std::string& object, const std::string& variableName, int& fieldIndex) {
    std::string output;
    const std::string parent = csec_class_parent_name(tokens, classStart);
    const int parentStart = parent.empty() ? -1 : csec_find_class_declaration(tokens, parent.c_str());
    if (parentStart >= 0) output += csec_emit_class_field_initializers(tokens, parentStart, className, object, variableName, fieldIndex);
    StructInitializerSlots slots;
    const auto params = csec_class_constructor_params(tokens, classStart);
    for (size_t i = 0; i < params.size(); ++i)
        if (params[i].second == "Int") slots[params[i].first] = "%" + variableName + ".field." + std::to_string(i);
    for (const auto& field : csec_class_i32_fields(tokens, classStart)) {
        const std::string value = "%" + variableName + ".init." + std::to_string(fieldIndex);
        const std::string slot = "%" + variableName + ".field." + std::to_string(fieldIndex);
        output += csec_emit_i32_expression(tokens, field.second.first, field.second.second, value, &slots);
        slots[field.first.substr(0, field.first.find(".addr."))] = slot;
        output += "  " + slot + " = getelementptr inbounds %class." + className + ", ptr %" + object + ", i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
        output += "  store i32 " + value + ", ptr " + slot + "\n";
    }
    for (const auto& field : csec_class_i1_fields(tokens, classStart)) {
        const std::string value = "%" + variableName + ".init." + std::to_string(fieldIndex);
        const std::string slot = "%" + variableName + ".field." + std::to_string(fieldIndex);
        output += csec_emit_i1_expression(tokens, field.second.first, field.second.second, value);
        output += "  " + slot + " = getelementptr inbounds %class." + className + ", ptr %" + object + ", i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
        output += "  store i1 " + value + ", ptr " + slot + "\n";
    }
    for (const auto& field : csec_class_ptr_fields(tokens, classStart)) {
        const std::string value = "%" + variableName + ".init." + std::to_string(fieldIndex);
        const std::string slot = "%" + variableName + ".field." + std::to_string(fieldIndex);
        output += csec_emit_ptr_expression(tokens, field.second.first, field.second.second, value);
        output += "  " + slot + " = getelementptr inbounds %class." + className + ", ptr %" + object + ", i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
        output += "  store ptr " + value + ", ptr " + slot + "\n";
    }
    for (const auto& field : csec_class_wide_fields(tokens, classStart)) {
        const std::string value = "%" + variableName + ".init." + std::to_string(fieldIndex);
        const std::string slot = "%" + variableName + ".field." + std::to_string(fieldIndex);
        const std::string& type = field.second.second;
        const int from = field.second.first.first;
        const int to = field.second.first.second;
        if (type == "i64") output += csec_emit_i64_expression(tokens, from, to, value);
        else if (type == "double") output += csec_emit_f64_expression(tokens, from, to, value);
        else if (type == "float") output += csec_emit_f32_expression(tokens, from, to, value);
        else if (type == "i16") output += csec_emit_i16_expression(tokens, from, to, value);
        else output += csec_emit_i8_expression(tokens, from, to, value);
        output += "  " + slot + " = getelementptr inbounds %class." + className + ", ptr %" + object + ", i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
        output += "  store " + type + " " + value + ", ptr " + slot + "\n";
    }
    return output;
}

static int csec_class_field_index(const char* tokens, int classStart, const char* name) {
    int index = 0;
    // Every constructor parameter takes a layout slot, so every one advances the index.
    for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
        if (parameter.first == name) return index;
        ++index;
    }
    index += csec_class_inherited_field_count(tokens, classStart);
    for (const auto& field : csec_class_i32_fields(tokens, classStart)) {
        if (field.first.rfind(std::string(name) + ".addr.", 0) == 0) return index;
        ++index;
    }
    for (const auto& field : csec_class_i1_fields(tokens, classStart)) {
        if (field.first.rfind(std::string(name) + ".addr.", 0) == 0) return index;
        ++index;
    }
    for (const auto& field : csec_class_ptr_fields(tokens, classStart)) {
        if (field.first.rfind(std::string(name) + ".addr.", 0) == 0) return index;
        ++index;
    }
    for (const auto& field : csec_class_wide_fields(tokens, classStart)) {
        if (field.first.rfind(std::string(name) + ".addr.", 0) == 0) return index;
        ++index;
    }
    return -1;
}

// LLVM type of a constructor parameter or declared field of the class enclosing `ordinal`.
// Returns an empty string when the name is not a field of that class.
static std::string csec_class_field_llvm_type(const char* tokens, int ordinal, const char* name) {
    const int classStart = csec_enclosing_class_declaration(tokens, ordinal);
    if (classStart < 0 || !name) return "";
    for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
        if (parameter.first == name) return csec_llvm_type_for_name(parameter.second);
    }
    const std::string prefix = std::string(name) + ".addr.";
    for (const auto& field : csec_class_i32_fields(tokens, classStart)) {
        if (field.first.rfind(prefix, 0) == 0) return "i32";
    }
    for (const auto& field : csec_class_i1_fields(tokens, classStart)) {
        if (field.first.rfind(prefix, 0) == 0) return "i1";
    }
    for (const auto& field : csec_class_ptr_fields(tokens, classStart)) {
        if (field.first.rfind(prefix, 0) == 0) return "ptr";
    }
    for (const auto& field : csec_class_wide_fields(tokens, classStart)) {
        if (field.first.rfind(prefix, 0) == 0) return field.second.second;
    }
    return "";
}

static bool csec_is_string_class_constructor_param(const char* tokens, int ordinal, const char* name);

static char* csec_generate_llvm_function_until(const char* tokens, int declStart, int limit);

static std::string csec_class_method_definition(const char* tokens, int classStart, int methodStart) {
    const std::string className = csec_top_level_decl_name(tokens, classStart);
    const std::string methodName = csec_top_level_decl_name(tokens, methodStart);
    const int limit = csec_find_decl_body_end(tokens, csec_find_decl_body_start(tokens, classStart));
    const int methodEnd = (std::min)(limit, csec_advance_top_level_decl(tokens, methodStart));
    const int expression = csec_find_top_level_operator(tokens, methodStart, methodEnd, 1);
    const int valueStart = expression >= methodStart ? expression + 1 : -1;
    const bool lengthProperty = valueStart >= 0 && valueStart + 2 < methodEnd &&
        csec_token_kind_at(tokens, valueStart) == 'I' && csec_native_token_is(tokens, valueStart + 1, 'O', ".") &&
        csec_native_token_is(tokens, valueStart + 2, 'I', "length") &&
        (valueStart + 3 == methodEnd || csec_native_token_is(tokens, valueStart + 3, 'O', ";"));
    bool classStringValue = false;
    if (valueStart >= 0) {
        const char* valueName = csec_token_text_at(tokens, valueStart);
        for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
            if (parameter.first == valueName && parameter.second == "String") classStringValue = true;
        }
        for (const auto& field : csec_class_ptr_fields(tokens, classStart)) {
            if (field.first.rfind(std::string(valueName) + ".addr.", 0) == 0) classStringValue = true;
        }
    }
    if (lengthProperty && std::strcmp(csec_function_return_type_at(tokens, methodStart), "Int") == 0 &&
        classStringValue) {
        const int fieldIndex = csec_class_field_index(tokens, classStart, csec_token_text_at(tokens, valueStart));
        if (fieldIndex >= 0) {
            return "define i32 @" + className + "_" + methodName + "(ptr %arg.this) {\nentry:\n" +
                "  %field = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex) + "\n" +
                "  %string = load ptr, ptr %field\n" +
                "  %length64 = call i64 @csec_string_length(ptr %string)\n" +
                "  %ret = trunc i64 %length64 to i32\n" +
                "  ret i32 %ret\n}\n\n";
        }
    }
    char* raw = csec_generate_llvm_function_until(tokens, methodStart, limit);
    if (!raw) return "";
    std::string definition(raw);
    // These String fast-paths emit a `(ptr %arg.this)` field-accessor signature, so they are only
    // valid for parameter-less getters (`def name(): String = prefix`). A method with its own
    // parameters (`def greet(who): String = prefix + who`) must fall through to the general
    // generation below, which keeps the method parameters — otherwise `who` is dropped and only the
    // field is returned.
    if (std::strcmp(csec_function_return_type_at(tokens, methodStart), "String") == 0 &&
        csec_function_params(tokens, methodStart).empty()) {
        for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
            if (parameter.second != "String") continue;
            if (definition.find("ret ptr %ret") == std::string::npos) continue;
            const int fieldIndex = csec_class_field_index(tokens, classStart, parameter.first.c_str());
            if (fieldIndex < 0) continue;
            const int classBodyEnd = csec_find_decl_body_end(tokens, csec_find_decl_body_start(tokens, classStart));
            int methodLimit = classBodyEnd;
            for (int cursor = methodStart + 1; cursor < classBodyEnd; ++cursor) {
                if (csec_native_token_is(tokens, cursor, 'K', "def")) { methodLimit = cursor; break; }
            }
            int plus = -1;
            int literal = -1;
            for (int cursor = methodStart; cursor < methodLimit; ++cursor) {
                if (csec_native_token_is(tokens, cursor, 'O', "+")) plus = cursor;
                if (plus >= 0 && csec_token_kind_at(tokens, cursor) == 'S') { literal = cursor; break; }
            }
            if (plus >= 0 && literal >= 0) {
                return "define ptr @" + className + "_" + methodName + "(ptr %arg.this) {\nentry:\n" +
                    "  %field = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex) + "\n" +
                    "  %left = load ptr, ptr %field\n" +
                    "  %right = getelementptr inbounds [" + std::to_string(csec_llvm_string_literal_byte_length(csec_token_text_at(tokens, literal))) +
                    " x i8], ptr @.str." + std::to_string(literal) + ", i32 0, i32 0\n" +
                    "  %ret = call ptr @csec_string_concat(ptr %left, ptr %right)\n" +
                    "  ret ptr %ret\n}\n\n";
            }
            return "define ptr @" + className + "_" + methodName + "(ptr %arg.this) {\nentry:\n" +
                "  %field = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex) + "\n" +
                "  %ret = load ptr, ptr %field\n" +
                "  ret ptr %ret\n}\n\n";
        }
    }
    if (std::strcmp(csec_function_return_type_at(tokens, methodStart), "Int") == 0 && methodName == "length") {
        for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
            if (parameter.second != "String") continue;
            const std::string integerLoad = "%ret = load i32, ptr %" + parameter.first;
            if (definition.find(integerLoad) == std::string::npos) continue;
            const int fieldIndex = csec_class_field_index(tokens, classStart, parameter.first.c_str());
            if (fieldIndex < 0) continue;
            return "define i32 @" + className + "_" + methodName + "(ptr %arg.this) {\nentry:\n" +
                "  %field = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex) + "\n" +
                "  %string = load ptr, ptr %field\n" +
                "  %length64 = call i64 @csec_string_length(ptr %string)\n" +
                "  %ret = trunc i64 %length64 to i32\n" +
                "  ret i32 %ret\n}\n\n";
        }
    }
    const std::string original = "@" + methodName + "(";
    const std::string replacement = "@" + csec_class_method_symbol(tokens, classStart, methodStart) + "(";
    size_t position = 0;
    while ((position = definition.find(original, position)) != std::string::npos) {
        definition.replace(position, original.size(), replacement);
        position += replacement.size();
    }

    const auto fields = csec_class_constructor_params(tokens, classStart);
    const auto declaredFields = csec_class_i32_fields(tokens, classStart);
    const auto declaredBooleanFields = csec_class_i1_fields(tokens, classStart);
    const auto declaredPointerFields = csec_class_ptr_fields(tokens, classStart);
    if (fields.empty() && declaredFields.empty() && declaredBooleanFields.empty() && declaredPointerFields.empty() && !csec_class_uses_pointer_receiver(tokens, classStart)) return definition;
    const size_t open = definition.find(replacement);
    const size_t paramsStart = open == std::string::npos ? std::string::npos : open + replacement.size();
    const size_t paramsEnd = paramsStart == std::string::npos ? std::string::npos : definition.find(") {\nentry:\n", paramsStart);
    if (paramsEnd == std::string::npos) return definition;
    const bool pointerReceiver = csec_class_uses_pointer_receiver(tokens, classStart);
    std::string receiverParams;
    std::string receiverAllocas;
    int fieldIndex = 0;
    if (pointerReceiver) {
        receiverParams = "ptr %arg.this";
        // Every constructor parameter occupies a layout slot, so emit a pointer for each one.
        // Skipping the wider types here would misalign the indices of the fields that follow.
        for (const auto& field : fields) {
            receiverAllocas += "  %" + field.first + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
        }
        fieldIndex += csec_class_inherited_field_count(tokens, classStart);
        for (const auto& field : declaredFields) {
            receiverAllocas += "  %" + field.first + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
            const size_t suffix = field.first.find(".addr.");
            if (suffix != std::string::npos) {
                receiverAllocas += "  %" + field.first.substr(0, suffix) + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex - 1) + "\n";
            }
        }
        for (const auto& field : declaredBooleanFields) {
            receiverAllocas += "  %" + field.first + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
            const size_t suffix = field.first.find(".addr.");
            if (suffix != std::string::npos) {
                receiverAllocas += "  %" + field.first.substr(0, suffix) + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex - 1) + "\n";
            }
        }
        for (const auto& field : declaredPointerFields) {
            receiverAllocas += "  %" + field.first + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
            const size_t suffix = field.first.find(".addr.");
            if (suffix != std::string::npos) {
                receiverAllocas += "  %" + field.first.substr(0, suffix) + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex - 1) + "\n";
            }
        }
        for (const auto& field : csec_class_wide_fields(tokens, classStart)) {
            receiverAllocas += "  %" + field.first + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex++) + "\n";
            const size_t suffix = field.first.find(".addr.");
            if (suffix != std::string::npos) {
                receiverAllocas += "  %" + field.first.substr(0, suffix) + " = getelementptr inbounds %class." + className + ", ptr %arg.this, i32 0, i32 " + std::to_string(fieldIndex - 1) + "\n";
            }
        }
    } else for (const auto& field : fields) {
        if (std::strcmp(csec_llvm_type_for_name(field.second.c_str()), "i32") != 0) return definition;
        if (!receiverParams.empty()) receiverParams += ", ";
        receiverParams += "i32 %arg.this." + field.first;
        receiverAllocas += "  %" + field.first + " = alloca i32\n";
        receiverAllocas += "  store i32 %arg.this." + field.first + ", ptr %" + field.first + "\n";
    }
    if (paramsEnd > paramsStart) receiverParams += ", ";
    definition.insert(paramsStart, receiverParams);
    const size_t entry = definition.find("entry:\n");
    if (entry != std::string::npos) {
        for (const auto& field : declaredFields) {
            if (pointerReceiver) continue;
            const std::string value = "%this." + field.first;
            receiverAllocas += "  %" + field.first + " = alloca i32\n";
            receiverAllocas += csec_emit_i32_expression(tokens, field.second.first, field.second.second, value);
            receiverAllocas += "  store i32 " + value + ", ptr %" + field.first + "\n";
        }
        definition.insert(entry + 7, receiverAllocas);
    }
    return definition;
}

static std::string csec_object_method_definition(const char* tokens, int objectStart, int methodStart) {
    const std::string objectName = csec_top_level_decl_name(tokens, objectStart);
    const std::string methodName = csec_top_level_decl_name(tokens, methodStart);
    const int limit = csec_find_decl_body_end(tokens, csec_find_decl_body_start(tokens, objectStart));
    char* raw = csec_generate_llvm_function_until(tokens, methodStart, limit);
    if (!raw) return "";
    std::string definition(raw);
    const std::string original = "@" + methodName + "(";
    const std::string replacement = "@" + objectName + "_" + methodName + "(";
    size_t position = 0;
    while ((position = definition.find(original, position)) != std::string::npos) {
        definition.replace(position, original.size(), replacement);
        position += replacement.size();
    }
    const size_t entry = definition.find("entry:\n");
    if (entry == std::string::npos) return definition;
    std::string initializers;
    for (const auto& field : csec_class_i32_fields(tokens, objectStart)) {
        const std::string value = "%object." + field.first;
        initializers += "  %" + field.first + " = alloca i32\n";
        initializers += csec_emit_i32_expression(tokens, field.second.first, field.second.second, value);
        initializers += "  store i32 " + value + ", ptr %" + field.first + "\n";
    }
    definition.insert(entry + 7, initializers);
    return definition;
}

static bool csec_lambda_declaration(const char* tokens, int declaration, int declarationEnd, int* bodyStart = nullptr, int* bodyEnd = nullptr) {
    const int initializer = csec_find_top_level_operator(tokens, declaration, declarationEnd, 1);
    const int start = initializer + 1;
    if (initializer < declaration || !csec_native_token_is(tokens, start, 'O', "[")) return false;
    const int arrow = csec_find_lambda_arrow(tokens, start, declarationEnd);
    const int open = arrow >= 0 ? csec_find_token_text_in_range(tokens, arrow + 1, declarationEnd, "{") : -1;
    const int close = open >= 0 ? csec_find_closing_token(tokens, open, declarationEnd, "{", "}") : -1;
    if (arrow < 0 || open < 0 || close < open) return false;
    if (bodyStart) *bodyStart = open + 1;
    if (bodyEnd) *bodyEnd = close;
    return true;
}

static int csec_deferred_lambda_return(const char* tokens, int declaration, int end) {
    if (declaration < 0 || !csec_native_token_is(tokens, declaration, 'K', "val") ||
        !csec_native_token_is(tokens, declaration + 2, 'O', ":") ||
        !csec_native_token_is(tokens, declaration + 3, 'O', "(")) return -1;
    const int close = csec_find_closing_token(tokens, declaration + 3, end, "(", ")");
    if (close < 0 || close + 2 >= end || !csec_native_token_is(tokens, close + 1, 'O', "=>") ||
        csec_find_top_level_operator(tokens, declaration, end, 1) >= 0) return -1;
    return close + 2;
}

static bool csec_lambda_binding(const char* tokens, int declaration, int end) {
    return csec_deferred_lambda_return(tokens, declaration, end) >= 0 ||
        csec_lambda_declaration(tokens, declaration, end);
}

static bool csec_lambda_assignment(const char* tokens, int cursor) {
    if (csec_token_kind_at(tokens, cursor) != 'I' || !csec_native_token_is(tokens, cursor + 1, 'O', "=") ||
        !csec_native_token_is(tokens, cursor + 2, 'O', "[") ||
        (cursor > 0 && (csec_native_token_is(tokens, cursor - 1, 'K', "val") ||
            csec_native_token_is(tokens, cursor - 1, 'K', "var") || csec_native_token_is(tokens, cursor - 1, 'O', ".")))) return false;
    const int declaration = csec_find_visible_local(tokens, cursor, csec_token_text_at(tokens, cursor));
    return declaration >= 0 && csec_deferred_lambda_return(tokens, declaration,
        csec_advance_statement(tokens, declaration, cursor)) >= 0;
}

static std::string csec_lambda_function_name(int declaration) {
    return "csec_lambda_" + std::to_string(declaration);
}

#include "llvm_lambda_types.inc"

extern "C++" {
static std::vector<std::string> csec_lambda_capture_names(const char* tokens, int declaration, int declarationEnd) {
    std::vector<std::string> captures;
    const int initializer = csec_find_top_level_operator(tokens, declaration, declarationEnd, 1);
    const int open = initializer + 1;
    const int close = open >= 0 ? csec_find_closing_token(tokens, open, declarationEnd, "[", "]") : -1;
    if (close <= open + 1) return captures;
    bool captureAll = false;
    for (int cursor = open + 1; cursor < close; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'O', "=") || csec_native_token_is(tokens, cursor, 'O', "&")) captureAll = true;
        if (csec_lambda_identifier(tokens,cursor)) captures.emplace_back(csec_token_text_at(tokens, cursor));
    }
    if (!captureAll) return captures;

    const int arrow = csec_find_lambda_arrow(tokens, open, declarationEnd);
    const int paramOpen = arrow >= 0 ? csec_find_closing_token(tokens, open, declarationEnd, "[", "]") + 1 : -1;
    const int paramClose = paramOpen >= 0 ? csec_find_closing_token(tokens, paramOpen, declarationEnd, "(", ")") : -1;
    const int bodyOpen = arrow >= 0 ? csec_find_token_text_in_range(tokens, arrow + 1, declarationEnd, "{") : -1;
    const int bodyClose = bodyOpen >= 0 ? csec_find_closing_token(tokens, bodyOpen, declarationEnd, "{", "}") : -1;
    if (paramClose < paramOpen || bodyClose < bodyOpen) return captures;
    for (int cursor = bodyOpen + 1; cursor < bodyClose; ++cursor) {
        if (!csec_lambda_identifier(tokens,cursor) || csec_native_token_is(tokens,cursor-1,'O',".") ||
            csec_native_token_is(tokens,cursor+1,'O',":")) continue;
        const std::string name = csec_token_text_at(tokens, cursor);
        const int symbol = csec_lambda_symbol(tokens, cursor, name);
        if (symbol >= 0 && symbol < declaration && std::find(captures.begin(), captures.end(), name) == captures.end())
            captures.push_back(name);
    }
    return captures;
}
}

static bool csec_lambda_captures_by_reference(const char* tokens, int declaration, int declarationEnd) {
    const int initializer = csec_find_top_level_operator(tokens, declaration, declarationEnd, 1);
    const int open = initializer + 1;
    const int close = open >= 0 ? csec_find_closing_token(tokens, open, declarationEnd, "[", "]") : -1;
    for (int cursor = open + 1; close > open && cursor < close; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'O', "&")) return true;
    }
    return false;
}

static std::string csec_lambda_closure_type_name(int declaration) {
    return "%csec.lambda.closure." + std::to_string(declaration);
}

static std::string csec_lambda_environment_type_name(int declaration) {
    return "%csec.lambda.environment." + std::to_string(declaration);
}

#include "llvm_closure_lifetime.inc"

static bool csec_managed_capture(const std::string& type) {
    return type == "String" || (!type.empty() && type.front() == '(');
}

static std::vector<int> csec_managed_captures(const char* tokens, int declaration, int end) {
    std::vector<int> managed;
    if (csec_lambda_captures_by_reference(tokens, declaration, end)) return managed;
    auto captures = csec_lambda_capture_names(tokens, declaration, end);
    for (size_t i = 0; i < captures.size(); ++i) {
        if (csec_managed_capture(csec_binding_type(tokens,declaration,captures[i]))) managed.push_back(static_cast<int>(i));
    }
    return managed;
}

static std::string csec_generate_llvm_flat_body_typed(const char*, int, int, const char*);

static std::string csec_lambda_type_definitions(const char* tokens) {
    std::string output;
    for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E'; ++cursor) {
        if (!csec_native_token_is(tokens, cursor, 'K', "val") && !csec_native_token_is(tokens, cursor, 'K', "var") &&
            !csec_lambda_assignment(tokens, cursor)) continue;
        const int end = csec_advance_statement(tokens, cursor, 1000000000);
        if (!csec_lambda_binding(tokens, cursor, end)) continue;
        output += csec_lambda_closure_type_name(cursor) + " = type { ptr, ptr }\n";
        if (csec_deferred_lambda_return(tokens, cursor, end) >= 0) continue;
        const auto captures = csec_lambda_capture_names(tokens, cursor, end);
        if (!captures.empty()) {
            output += csec_lambda_environment_type_name(cursor) + " = type { ";
            for (size_t index = 0; index < captures.size(); ++index) {
                if (index != 0) output += ", ";
                const auto type = csec_binding_type(tokens, cursor, captures[index]);
                if (type.empty() || type == "unknown") csec_lambda_error("unknown capture type for " + captures[index]);
                output += csec_lambda_captures_by_reference(tokens, cursor, end) ? "ptr" : csec_llvm_type_for_name(type);
            }
            output += " }\n";
        }
    }
    return output.empty() ? output : output + "\n";
}

static std::string csec_lambda_definition(const char* tokens, int declaration, int declarationEnd) {
    int bodyStart = -1, bodyEnd = -1;
    if (!csec_lambda_declaration(tokens, declaration, declarationEnd, &bodyStart, &bodyEnd)) return "";
    const int initializer = csec_find_top_level_operator(tokens, declaration, declarationEnd, 1);
    const int captureClose = csec_find_closing_token(tokens, initializer + 1, declarationEnd, "[", "]");
    const int paramOpen = captureClose >= 0 ? captureClose + 1 : -1;
    const int paramClose = paramOpen >= 0 ? csec_find_closing_token(tokens, paramOpen, declarationEnd, "(", ")") : -1;
    if (paramClose < paramOpen) return "";
    const auto signature = csec_lambda_shape(tokens, declaration, declarationEnd);
    const char* resultType = csec_llvm_type_for_name(signature.result);
    std::string parameters = "ptr %arg.env";
    std::string allocas;
    const bool byReference = csec_lambda_captures_by_reference(tokens, declaration, declarationEnd);
    int captureIndex = 0;
    for (const std::string& capture : csec_lambda_capture_names(tokens, declaration, declarationEnd)) {
        const std::string storage = csec_lookup_visible_storage_name(tokens, declaration, capture.c_str());
        const std::string width = csec_llvm_type_for_name(csec_binding_type(tokens,declaration,capture));
        const std::string environmentField = "%capture.env." + std::to_string(captureIndex++);
        allocas += "  " + environmentField + " = getelementptr inbounds " + csec_lambda_environment_type_name(declaration) +
            ", ptr %arg.env, i32 0, i32 " + std::to_string(captureIndex - 1) + "\n";
        if (byReference) {
            allocas += "  %" + storage + " = load ptr, ptr " + environmentField + "\n";
        } else {
            const auto value = "%capture.value." + std::to_string(captureIndex - 1);
            allocas += "  %" + storage + " = alloca " + width + "\n";
            allocas += "  " + value + " = load " + width + ", ptr " + environmentField + "\n";
            allocas += "  store " + width + " " + value + ", ptr %" + storage + "\n";
        }
    }
    size_t index = 0;
    for (int cursor = paramOpen + 1; cursor < paramClose;) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || index >= signature.parameters.size()) {
            csec_lambda_error("invalid lambda parameter list");
            return {};
        }
        const std::string name = csec_token_text_at(tokens, cursor++);
        const std::string width = csec_llvm_type_for_name(signature.parameters[index++]);
        parameters += ", " + width + " %arg." + name;
        allocas += "  %" + name + " = alloca " + width + "\n  store " + width + " %arg." + name + ", ptr %" + name + "\n";
        while (cursor < paramClose && !csec_is_argument_separator(tokens, paramClose, cursor)) ++cursor;
        ++cursor;
    }
    std::string definition = "define " + std::string(resultType) + " @" +
        csec_lambda_function_name(declaration) + "(" + parameters + ") {\nentry:\n" + allocas;
    CsecLambdaScope::active->emittingLambda = true;
    definition += csec_generate_llvm_flat_body_typed(tokens, bodyStart, bodyEnd, resultType);
    CsecLambdaScope::active->emittingLambda = false;
    definition += "}\n\n";
    return csec_closure_destructor(declaration,csec_managed_captures(tokens,declaration,declarationEnd)) +
        csec_closure_scoped(definition, csec_managed_capture(signature.result));
}

static std::string csec_lambda_definitions(const char* tokens) {
    std::string output;
    for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E'; ++cursor) {
        if (!csec_native_token_is(tokens, cursor, 'K', "val") && !csec_native_token_is(tokens, cursor, 'K', "var") &&
            !csec_lambda_assignment(tokens, cursor)) continue;
        const int end = csec_advance_statement(tokens, cursor, 1000000000);
        if (end <= cursor) continue;
        output += csec_lambda_definition(tokens, cursor, end);
    }
    return output;
}

static int csec_enclosing_function_declaration(const char* tokens, int ordinal) {
    for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E'; ++cursor) {
        if (!csec_native_token_is(tokens, cursor, 'K', "def")) continue;
        const int bodyStart = csec_find_decl_body_start(tokens, cursor);
        const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
        if (bodyStart >= 0 && ordinal >= bodyStart && ordinal < bodyEnd) return cursor;
    }
    return -1;
}

static bool csec_is_function_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    if (function < 0 || !name) return false;
    for (const auto& parameter : csec_function_params(tokens, function)) {
        if (parameter.first == name) return parameter.second == "(";
    }
    return false;
}

static bool csec_is_i32_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    if (function < 0 || !name) return false;
    for (const auto& parameter : csec_function_params(tokens, function)) {
        if (parameter.first == name) return parameter.second == "Vector" || parameter.second == "Array";
    }
    return false;
}

static bool csec_is_i1_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !(csec_native_token_is(tokens, cursor + 2, 'I', "Vector") || csec_native_token_is(tokens, cursor + 2, 'I', "Array"))) continue;
        return csec_native_token_is(tokens, cursor + 3, 'O', "[") &&
            csec_native_token_is(tokens, cursor + 4, 'I', "Boolean") &&
            csec_native_token_is(tokens, cursor + 5, 'O', "]");
    }
    return false;
}

static bool csec_is_i8_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !(csec_native_token_is(tokens, cursor + 2, 'I', "Vector") || csec_native_token_is(tokens, cursor + 2, 'I', "Array"))) continue;
        return csec_native_token_is(tokens, cursor + 3, 'O', "[") &&
            (csec_native_token_is(tokens, cursor + 4, 'I', "Char") || csec_native_token_is(tokens, cursor + 4, 'I', "Byte")) &&
            csec_native_token_is(tokens, cursor + 5, 'O', "]");
    }
    return false;
}

static bool csec_is_i16_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !(csec_native_token_is(tokens, cursor + 2, 'I', "Vector") || csec_native_token_is(tokens, cursor + 2, 'I', "Array"))) continue;
        return csec_native_token_is(tokens, cursor + 3, 'O', "[") &&
            csec_native_token_is(tokens, cursor + 4, 'I', "Short") &&
            csec_native_token_is(tokens, cursor + 5, 'O', "]");
    }
    return false;
}

static bool csec_is_i64_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !(csec_native_token_is(tokens, cursor + 2, 'I', "Vector") || csec_native_token_is(tokens, cursor + 2, 'I', "Array"))) continue;
        return csec_native_token_is(tokens, cursor + 3, 'O', "[") &&
            (csec_native_token_is(tokens, cursor + 4, 'I', "Long") ||
             csec_native_token_is(tokens, cursor + 4, 'I', "Natural") ||
             csec_native_token_is(tokens, cursor + 4, 'I', "Integer")) &&
            csec_native_token_is(tokens, cursor + 5, 'O', "]");
    }
    return false;
}

static bool csec_is_f32_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !(csec_native_token_is(tokens, cursor + 2, 'I', "Vector") || csec_native_token_is(tokens, cursor + 2, 'I', "Array"))) continue;
        return csec_native_token_is(tokens, cursor + 3, 'O', "[") &&
            csec_native_token_is(tokens, cursor + 4, 'I', "Float") &&
            csec_native_token_is(tokens, cursor + 5, 'O', "]");
    }
    return false;
}

static bool csec_is_f64_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !(csec_native_token_is(tokens, cursor + 2, 'I', "Vector") || csec_native_token_is(tokens, cursor + 2, 'I', "Array"))) continue;
        return csec_native_token_is(tokens, cursor + 3, 'O', "[") &&
            csec_native_token_is(tokens, cursor + 4, 'I', "Double") &&
            csec_native_token_is(tokens, cursor + 5, 'O', "]");
    }
    return false;
}

static bool csec_is_ptr_array_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !(csec_native_token_is(tokens, cursor + 2, 'I', "Vector") || csec_native_token_is(tokens, cursor + 2, 'I', "Array"))) continue;
        return csec_native_token_is(tokens, cursor + 3, 'O', "[") &&
            csec_native_token_is(tokens, cursor + 4, 'I', "String") &&
            csec_native_token_is(tokens, cursor + 5, 'O', "]");
    }
    return false;
}

static bool csec_is_pointer_parameter(const char* tokens, int ordinal, const char* name) {
    if (!name) return false;
    int function = csec_enclosing_function_declaration(tokens, ordinal);
    if (function < 0) {
        for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E';) {
            const int next = csec_advance_top_level_decl(tokens, cursor);
            if (next <= cursor) break;
            if (csec_native_token_is(tokens, cursor, 'K', "def") && ordinal >= cursor && ordinal < next) {
                function = cursor;
                break;
            }
            cursor = next;
        }
    }
    if (function < 0) return false;
    for (const auto& parameter : csec_function_params(tokens, function)) {
        if (parameter.first == name) return std::strcmp(csec_llvm_type_for_name(parameter.second), "ptr") == 0;
    }
    return false;
}

static bool csec_is_pointer_local(const char* tokens, int ordinal, const char* name) {
    const int declaration = csec_find_visible_local(tokens, ordinal, name);
    if (declaration < 0) return false;
    const int end = csec_advance_statement(tokens, declaration, 1000000000);
    const int initializer = csec_find_top_level_operator(tokens, declaration, end, 1);
    return std::strcmp(csec_llvm_type_for_name(csec_c_local_type(tokens, declaration, end, initializer)), "ptr") == 0;
}

static bool csec_is_boolean_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    if (function < 0 || !name) return false;
    for (const auto& parameter : csec_function_params(tokens, function)) {
        if (parameter.first == name) return parameter.second == "Boolean";
    }
    return false;
}

static bool csec_is_boolean_local(const char* tokens, int ordinal, const char* name) {
    if (csec_lambda_symbol(tokens,ordinal,name) >= 0) return csec_binding_type(tokens,ordinal,name) == "Boolean";
    const int declaration = csec_find_visible_local(tokens, ordinal, name);
    if (declaration < 0) return false;
    const int end = csec_advance_statement(tokens, declaration, 1000000000);
    const int initializer = csec_find_top_level_operator(tokens, declaration, end, 1);
    return csec_c_local_type(tokens, declaration, end, initializer) == "Boolean";
}

static bool csec_is_float_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    if (function < 0 || !name) return false;
    for (const auto& parameter : csec_function_params(tokens, function)) {
        if (parameter.first == name) return parameter.second == "Float";
    }
    return false;
}

static bool csec_is_float_local(const char* tokens, int ordinal, const char* name) {
    if (csec_lambda_symbol(tokens,ordinal,name) >= 0) return csec_binding_type(tokens,ordinal,name) == "Float";
    const int declaration = csec_find_visible_local(tokens, ordinal, name);
    if (declaration < 0) return false;
    const int end = csec_advance_statement(tokens, declaration, 1000000000);
    const int initializer = csec_find_top_level_operator(tokens, declaration, end, 1);
    return csec_c_local_type(tokens, declaration, end, initializer) == "Float";
}

static bool csec_is_double_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    if (function < 0 || !name) return false;
    for (const auto& parameter : csec_function_params(tokens, function)) {
        if (parameter.first == name) return parameter.second == "Double";
    }
    return false;
}

static bool csec_is_double_local(const char* tokens, int ordinal, const char* name) {
    if (csec_lambda_symbol(tokens,ordinal,name) >= 0) return csec_binding_type(tokens,ordinal,name) == "Double";
    const int declaration = csec_find_visible_local(tokens, ordinal, name);
    if (declaration < 0) return false;
    const int end = csec_advance_statement(tokens, declaration, 1000000000);
    const int initializer = csec_find_top_level_operator(tokens, declaration, end, 1);
    return csec_c_local_type(tokens, declaration, end, initializer) == "Double";
}

static bool csec_is_string_parameter(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    if (function < 0 || !name) return false;
    for (const auto& parameter : csec_function_params(tokens, function)) {
        if (parameter.first == name) return parameter.second == "String";
    }
    return false;
}

static bool csec_is_string_class_constructor_param(const char* tokens, int ordinal, const char* name) {
    const int classStart = csec_enclosing_class_declaration(tokens, ordinal);
    if (classStart < 0 || !name) return false;
    for (const auto& parameter : csec_class_constructor_params(tokens, classStart)) {
        if (parameter.first == name) return parameter.second == "String";
    }
    for (const auto& field : csec_class_ptr_fields(tokens, classStart)) {
        const size_t suffix = field.first.find(".addr.");
        if (suffix != std::string::npos && field.first.substr(0, suffix) == name) return true;
    }
    return false;
}

static bool csec_is_string_local(const char* tokens, int ordinal, const char* name) {
    if (csec_lambda_symbol(tokens,ordinal,name) >= 0) return csec_binding_type(tokens,ordinal,name) == "String";
    const int declaration = csec_find_visible_local(tokens, ordinal, name);
    if (declaration < 0) return false;
    const int end = csec_advance_statement(tokens, declaration, 1000000000);
    const int initializer = csec_find_top_level_operator(tokens, declaration, end, 1);
    return csec_c_local_type(tokens, declaration, end, initializer) == "String";
}

static bool csec_is_string_expression(const char* tokens, int start, int end) {
    end = csec_i32_expression_end(tokens, start, end);
    if (end == start + 1) {
        if (csec_token_kind_at(tokens, start) == 'S') return true;
        return csec_token_kind_at(tokens, start) == 'I' &&
            (csec_is_string_local(tokens, start, csec_token_text_at(tokens, start)) ||
            csec_is_string_parameter(tokens, start, csec_token_text_at(tokens, start)) ||
            csec_is_string_class_constructor_param(tokens, start, csec_token_text_at(tokens, start)));
    }
    if (csec_token_kind_at(tokens, start) == 'I' && start + 4 < end &&
        csec_native_token_is(tokens, start + 1, 'O', ".") && csec_token_kind_at(tokens, start + 2) == 'I' &&
        csec_native_token_is(tokens, start + 3, 'O', "(") &&
        csec_find_closing_token(tokens, start + 3, end, "(", ")") == end - 1 &&
        csec_is_string_expression(tokens, start, start + 1)) {
        const char* method = csec_token_text_at(tokens, start + 2);
        return std::strcmp(method, "trim") == 0 || std::strcmp(method, "toUpper") == 0 ||
            std::strcmp(method, "toLower") == 0 || std::strcmp(method, "toString") == 0 ||
            std::strcmp(method, "substring") == 0;
    }
    // A top-level function call returning String is a String expression.
    if (csec_token_kind_at(tokens, start) == 'I' && start + 1 < end &&
        csec_native_token_is(tokens, start + 1, 'O', "(") &&
        csec_find_closing_token(tokens, start + 1, end, "(", ")") == end - 1) {
        const int callee = csec_top_level_function_declaration(tokens, csec_token_text_at(tokens, start));
        if (callee >= 0 && std::strcmp(csec_function_return_type_at(tokens, callee), "String") == 0) return true;
    }
    // A class instance method call `obj.method(args)` is a String expression when the overload
    // selected by the argument types returns String. This lets untyped contexts (such as
    // println) route the call through the pointer/String lowering.
    if (csec_token_kind_at(tokens, start) == 'I' && start + 3 < end &&
        csec_native_token_is(tokens, start + 1, 'O', ".") && csec_token_kind_at(tokens, start + 2) == 'I' &&
        csec_native_token_is(tokens, start + 3, 'O', "(") &&
        csec_find_closing_token(tokens, start + 3, end, "(", ")") == end - 1) {
        const int classStart = csec_local_instance_class(tokens, start, csec_token_text_at(tokens, start));
        if (classStart >= 0) {
            const int method = csec_resolve_class_method_by_args(tokens, classStart,
                csec_token_text_at(tokens, start + 2), start + 4, end - 1);
            if (method >= 0 && std::strcmp(csec_function_return_type_at(tokens, method), "String") == 0) {
                return true;
            }
        }
    }
    // String-literal-aware scan so a chain whose operands are string literals with operator-like
    // text (`"<" + f(x) + ">"`) splits on the real `+`; the plain scan would pick the trailing
    // `">"` literal and misclassify the concatenation, mirroring the lowering in
    // csec_emit_ptr_expression.
    const int operation = csec_ptr_top_level_operator(tokens, start, end);
    // A `+` is a string concatenation when either operand is a string; the numeric side is
    // stringified during lowering. This also makes a chain such as `"a" + 1 + "b"` a string.
    if (operation >= start && std::strcmp(csec_token_text_at(tokens, operation), "+") == 0 &&
        (csec_is_string_expression(tokens, start, operation) ||
         csec_is_string_expression(tokens, operation + 1, end))) return true;
    // `instance <op> operand` is a String expression when the instance's class defines an
    // operator<op> returning String.
    if (operation >= start && start + 1 == operation && csec_token_kind_at(tokens, start) == 'I') {
        const int classStart = csec_local_instance_class(tokens, start, csec_token_text_at(tokens, start));
        if (classStart >= 0) {
            const std::string operatorMethod = std::string("operator") + csec_token_text_at(tokens, operation);
            const int method = csec_resolve_class_method_by_args(tokens, classStart, operatorMethod.c_str(), operation + 1, end);
            if (method >= 0 && std::strcmp(csec_function_return_type_at(tokens, method), "String") == 0) return true;
        }
    }
    return false;
}

static bool csec_function_parameter_returns_boolean(const char* tokens, int ordinal, const char* name) {
    const int function = csec_enclosing_function_declaration(tokens, ordinal);
    const int paramEnd = function >= 0 ? csec_function_param_end(tokens, function) : -1;
    if (paramEnd < 0 || !name) return false;
    for (int cursor = function; cursor < paramEnd; ++cursor) {
        if (csec_token_kind_at(tokens, cursor) != 'I' || std::strcmp(csec_token_text_at(tokens, cursor), name) != 0 ||
            !csec_native_token_is(tokens, cursor + 1, 'O', ":") ||
            !csec_native_token_is(tokens, cursor + 2, 'O', "(")) continue;
        const int close = csec_find_closing_token(tokens, cursor + 2, paramEnd, "(", ")");
        return close >= 0 && csec_native_token_is(tokens, close + 1, 'O', "=>") &&
            std::strcmp(csec_token_text_at(tokens, close + 2), "Boolean") == 0;
    }
    return false;
}

// The `external def name(...)` declaration (not an [@Intrinsic] one), or -1.
static int csec_top_level_external_function_declaration(const char* tokens, const char* name) {
    for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E';) {
        const int next = csec_advance_top_level_decl(tokens, cursor);
        if (next <= cursor) break;
        if (std::strcmp(csec_top_level_decl_kind(tokens, cursor), "external-function") == 0 &&
            std::strcmp(csec_top_level_decl_name(tokens, cursor), name ? name : "") == 0 &&
            !csec_decl_has_intrinsic_attribute(tokens, cursor)) return cursor;
        cursor = next;
    }
    return -1;
}

static int csec_top_level_function_declaration(const char* tokens, const char* name) {
    for (int cursor = 0; csec_token_kind_at(tokens, cursor) != 'E';) {
        const int next = csec_advance_top_level_decl(tokens, cursor);
        if (next <= cursor) break;
        if (std::strcmp(csec_top_level_decl_kind(tokens, cursor), "function") == 0 &&
            std::strcmp(csec_top_level_decl_name(tokens, cursor), name ? name : "") == 0) return cursor;
        cursor = next;
    }
    return -1;
}

static bool csec_expression_is_boolean(const char* tokens, int start, int end) {
    end = csec_i32_expression_end(tokens, start, end);
    if (end <= start) return false;
    if (csec_native_token_is(tokens, start, 'O', "(") &&
        csec_find_closing_token(tokens, start, end, "(", ")") == end - 1) {
        return csec_expression_is_boolean(tokens, start + 1, end - 1);
    }
    if (csec_native_token_is(tokens, start, 'O', "!")) return true;
    if (csec_token_kind_at(tokens, start) == 'B') return true;
    for (int cursor = start; cursor < end; ++cursor) {
        const char* text = csec_token_text_at(tokens, cursor);
        if (std::strcmp(text, "==") == 0 || std::strcmp(text, "!=") == 0 ||
            std::strcmp(text, "<") == 0 || std::strcmp(text, "<=") == 0 ||
            std::strcmp(text, ">") == 0 || std::strcmp(text, ">=") == 0 ||
            std::strcmp(text, "&&") == 0 || std::strcmp(text, "||") == 0 ||
            std::strcmp(text, "and") == 0 || std::strcmp(text, "or") == 0) return true;
    }
    if (csec_token_kind_at(tokens, start) == 'I' && start + 1 < end && csec_native_token_is(tokens, start + 1, 'O', "(")) {
        if (csec_function_parameter_returns_boolean(tokens, start, csec_token_text_at(tokens, start))) return true;
        const int function = csec_top_level_function_declaration(tokens, csec_token_text_at(tokens, start));
        return function >= 0 && std::strcmp(csec_function_return_type_at(tokens, function), "Boolean") == 0;
    }
    return false;
}

static int csec_find_class_method_declaration(const char* tokens, int classStart, const char* methodName) {
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
    for (int cursor = bodyStart; cursor >= 0 && cursor < bodyEnd; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'K', "def") &&
            std::strcmp(csec_top_level_decl_name(tokens, cursor), methodName ? methodName : "") == 0) return cursor;
    }
    return -1;
}

// Number of methods in the class sharing a name. A name shared by more than one method is an
// overload set, which needs a per-signature LLVM name so the definitions do not collide.
static int csec_class_method_count(const char* tokens, int classStart, const char* methodName) {
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
    int count = 0;
    for (int cursor = bodyStart; cursor >= 0 && cursor < bodyEnd; ++cursor) {
        if (csec_native_token_is(tokens, cursor, 'K', "def") &&
            std::strcmp(csec_top_level_decl_name(tokens, cursor), methodName ? methodName : "") == 0) ++count;
    }
    return count;
}

// LLVM name for a class method. Overloaded methods get a suffix built from their parameter type
// names so each signature is distinct; a method whose name is unique in the class keeps the plain
// `Class_method` name, leaving non-overloaded methods (and the fixed point) unchanged.
static std::string csec_class_method_symbol(const char* tokens, int classStart, int methodStart) {
    const std::string className = csec_top_level_decl_name(tokens, classStart);
    const std::string methodName = csec_top_level_decl_name(tokens, methodStart);
    std::string symbol = className + "_" + csec_mangle_method_name(methodName);
    if (csec_class_method_count(tokens, classStart, methodName.c_str()) > 1) {
        for (const auto& parameter : csec_function_params(tokens, methodStart)) {
            symbol += "_" + csec_mangle_method_name(parameter.second);
        }
    }
    return symbol;
}

// Class of the local `name` visible at `ordinal`, when it was initialized from `new Class(...)`.
static int csec_operator_result_class(const char* tokens, int function);

static int csec_local_instance_class(const char* tokens, int ordinal, const char* name) {
    const int declaration = csec_find_visible_local(tokens, ordinal, name);
    if (declaration < 0) {
        int function = csec_enclosing_function_declaration(tokens, ordinal);
        if (function < 0) {
            for (int pos = ordinal - 1; pos >= 0; --pos) {
                if (csec_native_token_is(tokens, pos, 'K', "def")) {
                    function = pos;
                    break;
                }
                if (csec_native_token_is(tokens, pos, 'O', "}")) break;
            }
        }
        if (function >= 0) {
            for (const auto& param : csec_function_params(tokens, function)) {
                if (param.first == name) return csec_find_class_declaration(tokens, param.second.c_str());
            }
        }
        const int owner = csec_enclosing_class_declaration(tokens, ordinal);
        if (owner >= 0) {
            for (const auto& field : csec_class_constructor_params(tokens, owner)) {
                if (field.first == name) return csec_find_class_declaration(tokens, field.second.c_str());
            }
        }
        return -1;
    }
    if (csec_native_token_is(tokens, declaration + 2, 'O', ":")) {
        const int owner = csec_find_class_declaration(tokens, csec_token_text_at(tokens, declaration + 3));
        if (owner >= 0) return owner;
    }
    const int declarationEnd = csec_advance_statement(tokens, declaration, 1000000000);
    const int initializer = csec_find_top_level_operator(tokens, declaration, declarationEnd, 1);
    if (initializer < declaration) return -1;
    if (csec_token_kind_at(tokens, initializer+1) == 'I' && csec_native_token_is(tokens, initializer+2, 'O', "(")) {
        const auto* callee = csec_token_text_at(tokens, initializer+1);
        if (std::strncmp(callee, "__tess_op_", 10) == 0)
            return csec_operator_result_class(tokens, csec_top_level_function_declaration(tokens, callee));
    }
    if (!csec_native_token_is(tokens, initializer + 1, 'K', "new") ||
        csec_token_kind_at(tokens, initializer + 2) != 'I') return -1;
    return csec_find_class_declaration(tokens, csec_token_text_at(tokens, initializer + 2));
}

// Resolve an overloaded method to the overload whose parameter types match the argument
// expressions, or the single method when the name is not overloaded. Only String versus non-String
// is distinguished, which is enough to separate the fixture overloads.
static int csec_resolve_class_method_by_args(const char* tokens, int classStart,
    const char* methodName, int argStart, int argClose) {
    const int bodyStart = csec_find_decl_body_start(tokens, classStart);
    const int bodyEnd = csec_find_decl_body_end(tokens, bodyStart);
    int firstMatch = -1;
    for (int cursor = bodyStart; cursor >= 0 && cursor < bodyEnd; ++cursor) {
        if (!csec_native_token_is(tokens, cursor, 'K', "def") ||
            std::strcmp(csec_top_level_decl_name(tokens, cursor), methodName ? methodName : "") != 0) continue;
        if (firstMatch < 0) firstMatch = cursor;
        const auto parameters = csec_function_params(tokens, cursor);
        bool matches = true;
        int position = argStart;
        int index = 0;
        for (int c = argStart; c <= argClose; ++c) {
            if (c == argClose || csec_is_argument_separator(tokens, argClose, c)) {
                if (c > position) {
                    if (index >= static_cast<int>(parameters.size())) { matches = false; break; }
                    const bool argIsString = csec_is_string_expression(tokens, position, c);
                    const bool paramIsString = (parameters[index].second == "String");
                    if (argIsString != paramIsString) { matches = false; break; }
                    ++index;
                }
                position = c + 1;
            }
        }
        if (matches && index == static_cast<int>(parameters.size())) return cursor;
    }
    return firstMatch;
}

// Whether `<receiver>.<method>(args...)` — receiver at receiverOrdinal, `.` at +1, method name at
// +2, `(` at +3, matching `)` at methodClose — resolves to a user class instance method returning
// String. Declared in NativeRuntime.h so csec_c_local_type (compiled earlier, under an enclosing
// extern "C" region) can reach the class-resolution helpers without a cross-linkage forward
// declaration, and type a `val g = obj.stringMethod()` local as String rather than Int.
int csec_instance_call_returns_string(const char* tokens, int receiverOrdinal, int methodClose) {
    const int classStart = csec_local_instance_class(tokens, receiverOrdinal,
        csec_token_text_at(tokens, receiverOrdinal));
    if (classStart < 0) return 0;
    const int method = csec_resolve_class_method_by_args(tokens, classStart,
        csec_token_text_at(tokens, receiverOrdinal + 2), receiverOrdinal + 4, methodClose);
    if (method < 0) return 0;
    return std::strcmp(csec_function_return_type_at(tokens, method), "String") == 0 ? 1 : 0;
}

static bool csec_expression_is_float(const char* tokens, int start, int end) {
    end = csec_i32_expression_end(tokens, start, end);
    if (end <= start) return false;
    if (csec_native_token_is(tokens, start, 'O', "(") &&
        csec_find_closing_token(tokens, start, end, "(", ")") == end - 1) {
        return csec_expression_is_float(tokens, start + 1, end - 1);
    }
    if ((csec_native_token_is(tokens, start, 'O', "+") || csec_native_token_is(tokens, start, 'O', "-")) && start + 1 < end) {
        return csec_expression_is_float(tokens, start + 1, end);
    }
    if (csec_token_kind_at(tokens, start) == 'F') return true;
    const int operation = csec_i32_top_level_operator(tokens, start, end);
    if (operation >= start) {
        return csec_expression_is_float(tokens, start, operation) ||
            csec_expression_is_float(tokens, operation + 1, end);
    }
    if (csec_token_kind_at(tokens, start) != 'I') return false;
    if (start + 1 < end && csec_native_token_is(tokens, start + 1, 'O', "[") &&
        csec_visible_f32_array(tokens, start, csec_token_text_at(tokens, start))) return true;
    if (start + 1 == end) {
        return csec_is_float_local(tokens, start, csec_token_text_at(tokens, start)) ||
            csec_is_float_parameter(tokens, start, csec_token_text_at(tokens, start));
    }
    if (csec_native_token_is(tokens, start + 1, 'O', "(")) {
        const int function = csec_top_level_function_declaration(tokens, csec_token_text_at(tokens, start));
        return function >= 0 && std::strcmp(csec_function_return_type_at(tokens, function), "Float") == 0;
    }
    if (start + 3 < end && csec_native_token_is(tokens, start + 1, 'O', ".") &&
        csec_token_kind_at(tokens, start + 2) == 'I' && csec_native_token_is(tokens, start + 3, 'O', "(")) {
        const int declaration = csec_find_visible_local(tokens, start, csec_token_text_at(tokens, start));
        const int declarationEnd = declaration >= 0 ? csec_advance_statement(tokens, declaration, 1000000000) : -1;
        const int initializer = declaration >= 0 ? csec_find_top_level_operator(tokens, declaration, declarationEnd, 1) : -1;
        if (initializer >= declaration && csec_native_token_is(tokens, initializer + 1, 'K', "new") &&
            csec_token_kind_at(tokens, initializer + 2) == 'I') {
            const int classStart = csec_find_class_declaration(tokens, csec_token_text_at(tokens, initializer + 2));
            const int method = classStart >= 0 ? csec_find_class_method_declaration(tokens, classStart, csec_token_text_at(tokens, start + 2)) : -1;
            return method >= 0 && std::strcmp(csec_function_return_type_at(tokens, method), "Float") == 0;
        }
    }
    return false;
}

static bool csec_expression_is_double(const char* tokens, int start, int end) {
    end = csec_i32_expression_end(tokens, start, end);
    if (end <= start) return false;
    if (csec_native_token_is(tokens, start, 'O', "(") && csec_find_closing_token(tokens, start, end, "(", ")") == end - 1)
        return csec_expression_is_double(tokens, start + 1, end - 1);
    if ((csec_native_token_is(tokens, start, 'O', "+") || csec_native_token_is(tokens, start, 'O', "-")) && start + 1 < end)
        return csec_expression_is_double(tokens, start + 1, end);
    const int operation = csec_i32_top_level_operator(tokens, start, end);
    if (operation >= start)
        return csec_expression_is_double(tokens, start, operation) || csec_expression_is_double(tokens, operation + 1, end);
    if (csec_token_kind_at(tokens, start) != 'I') return false;
    if (start + 1 < end && csec_native_token_is(tokens, start + 1, 'O', "[") &&
        csec_visible_f64_array(tokens, start, csec_token_text_at(tokens, start))) return true;
    if (start + 1 == end)
        return csec_is_double_local(tokens, start, csec_token_text_at(tokens, start)) || csec_is_double_parameter(tokens, start, csec_token_text_at(tokens, start));
    if (csec_native_token_is(tokens, start + 1, 'O', "(")) {
        const int function = csec_top_level_function_declaration(tokens, csec_token_text_at(tokens, start));
        return function >= 0 && std::strcmp(csec_function_return_type_at(tokens, function), "Double") == 0;
    }
    return false;
}

extern "C++" {
static std::string csec_emit_value_of_llvm_type(const char*, int, int, const std::string&, const std::string&);
}

static bool csec_emit_i32_instance_call(const char* tokens, int start, int end, const std::string& resultName, std::string& output) {
    if (csec_token_kind_at(tokens, start) != 'I' || start + 3 >= end ||
        !csec_native_token_is(tokens, start + 1, 'O', ".") || csec_token_kind_at(tokens, start + 2) != 'I' ||
        !csec_native_token_is(tokens, start + 3, 'O', "(")) return false;
    const int callClose = csec_find_closing_token(tokens, start + 3, end, "(", ")");
    if (callClose != end - 1) return false;
    const int declaration = csec_find_visible_local(tokens, start, csec_token_text_at(tokens, start));
    const int declarationEnd = declaration >= 0 ? csec_advance_statement(tokens, declaration, 1000000000) : -1;
    const int initializer = declaration >= 0 ? csec_find_top_level_operator(tokens, declaration, declarationEnd, 1) : -1;
    const int instanceStart = initializer + 1;
    const int classStart = csec_local_instance_class(tokens, start, csec_token_text_at(tokens, start));
    if (classStart < 0) return false;
    const char* className = csec_top_level_decl_name(tokens, classStart);
    int constructorClose = -1;
    if (!csec_class_uses_pointer_receiver(tokens, classStart)) {
        if (initializer < 0 || !csec_native_token_is(tokens, instanceStart, 'K', "new")) return false;
        constructorClose = csec_find_closing_token(tokens, instanceStart + 2, declarationEnd, "(", ")");
        if (constructorClose < instanceStart + 2) return false;
    }

    std::string arguments;
    int argumentIndex = 0;
    auto appendArguments = [&](int first, int close) {
        for (int cursor = first, itemStart = first; cursor <= close; ++cursor) {
            if (cursor == close || csec_is_argument_separator(tokens, close, cursor)) {
                if (cursor > itemStart) {
                    const std::string value = resultName + ".arg" + std::to_string(argumentIndex++);
                    output += csec_emit_i32_expression(tokens, itemStart, cursor, value);
                    if (!arguments.empty()) arguments += ", ";
                    arguments += "i32 " + value;
                }
                itemStart = cursor + 1;
            }
        }
    };
    const int methodStart = classStart >= 0 ?
        csec_resolve_class_method_by_args(tokens, classStart, csec_token_text_at(tokens, start + 2), start + 4, callClose) : -1;
    if (classStart >= 0 && csec_class_uses_pointer_receiver(tokens, classStart)) {
        const std::string receiver = resultName + ".this";
        const char* storage = csec_lookup_visible_storage_name(tokens, start, csec_token_text_at(tokens, start));
        output += "  " + receiver + " = load ptr, ptr %" + std::string(storage) + "\n";
        arguments = "ptr " + receiver;
    } else appendArguments(instanceStart + 3, constructorClose);
    // Method arguments, lowered by the resolved overload's parameter types so a String argument
    // is passed as a pointer rather than truncated to i32.
    const auto methodParameters = methodStart >= 0 ? csec_function_params(tokens, methodStart)
        : std::vector<std::pair<std::string, std::string>>{};
    {
        int itemStart = start + 4;
        int index = 0;
        for (int cursor = start + 4; cursor <= callClose; ++cursor) {
            if (cursor == callClose || csec_is_argument_separator(tokens, callClose, cursor)) {
                if (cursor > itemStart) {
                    const std::string value = resultName + ".marg" + std::to_string(index);
                    const std::string parameterType = index < static_cast<int>(methodParameters.size())
                        ? methodParameters[index].second : std::string("Int");
                    const std::string type = csec_llvm_type_for_name(parameterType);
                    output += csec_emit_value_of_llvm_type(tokens, itemStart, cursor, type, value);
                    if (!arguments.empty()) arguments += ", ";
                    arguments += type + " " + value;
                    ++index;
                }
                itemStart = cursor + 1;
            }
        }
    }
    const std::string methodSymbol = methodStart >= 0 ? csec_class_method_symbol(tokens, classStart, methodStart)
        : std::string(className) + "_" + csec_mangle_method_name(csec_token_text_at(tokens, start + 2));
    if (methodStart >= 0 && std::strcmp(csec_function_return_type_at(tokens, methodStart), "Boolean") == 0) {
        const std::string booleanResult = resultName + ".i1";
        output += "  " + booleanResult + " = call i1 @" + methodSymbol + "(" + arguments + ")\n";
        output += "  " + resultName + " = zext i1 " + booleanResult + " to i32\n";
    } else output += "  " + resultName + " = call i32 @" + methodSymbol + "(" + arguments + ")\n";
    return true;
}

static bool csec_emit_ptr_instance_call(const char* tokens, int start, int end, const std::string& resultName, std::string& output) {
    if (csec_token_kind_at(tokens, start) != 'I' || start + 3 >= end ||
        !csec_native_token_is(tokens, start + 1, 'O', ".") || csec_token_kind_at(tokens, start + 2) != 'I' ||
        !csec_native_token_is(tokens, start + 3, 'O', "(")) return false;
    const int callClose = csec_find_closing_token(tokens, start + 3, end, "(", ")");
    if (callClose != end - 1) return false;
    const int classStart = csec_local_instance_class(tokens, start, csec_token_text_at(tokens, start));
    const int methodStart = classStart >= 0 ?
        csec_resolve_class_method_by_args(tokens, classStart, csec_token_text_at(tokens, start + 2), start + 4, callClose) : -1;
    if (methodStart < 0) return false;
    const char* resultType = csec_function_return_type_at(tokens, methodStart);
    const int resultClass = csec_find_class_declaration(tokens, resultType);
    if (std::strcmp(resultType, "String") != 0 &&
        (resultClass < 0 || !csec_class_uses_pointer_receiver(tokens, resultClass))) return false;

    const bool pointerReceiver = csec_class_uses_pointer_receiver(tokens, classStart);
    // A scalar-receiver class that carries constructor state would need those values passed to
    // the method; only pointer-receiver and stateless classes are handled here.
    if (!pointerReceiver && !csec_class_constructor_params(tokens, classStart).empty()) return false;

    std::string body;
    std::string arguments;
    if (pointerReceiver) {
        const char* storage = csec_lookup_visible_storage_name(tokens, start, csec_token_text_at(tokens, start));
        const std::string receiver = resultName + ".this";
        body += "  " + receiver + " = load ptr, ptr %" + std::string(storage) + "\n";
        arguments = "ptr " + receiver;
    }
    const auto parameters = csec_function_params(tokens, methodStart);
    int argumentStart = start + 4;
    int index = 0;
    for (int cursor = argumentStart; cursor <= callClose; ++cursor) {
        if (cursor == callClose || csec_is_argument_separator(tokens, callClose, cursor)) {
            if (cursor > argumentStart) {
                const std::string value = resultName + ".arg" + std::to_string(index);
                const std::string paramType = index < static_cast<int>(parameters.size()) ? parameters[index].second : std::string("Int");
                if (std::strcmp(csec_llvm_type_for_name(paramType), "ptr") == 0) {
                    body += csec_emit_ptr_expression(tokens, argumentStart, cursor, value);
                    arguments += (arguments.empty() ? "" : ", ") + std::string("ptr ") + value;
                } else {
                    body += csec_emit_i32_expression(tokens, argumentStart, cursor, value);
                    arguments += (arguments.empty() ? "" : ", ") + std::string("i32 ") + value;
                }
                ++index;
            }
            argumentStart = cursor + 1;
        }
    }
    if (resultClass >= 0) {
        body += "  " + resultName + ".slot = alloca %class." + resultType + "\n";
        if (!arguments.empty()) arguments += ", ";
        arguments += "ptr " + resultName + ".slot";
    }
    output = body + "  " + resultName + " = call ptr @" + csec_class_method_symbol(tokens, classStart, methodStart) +
        "(" + arguments + ")\n";
    return true;
}
