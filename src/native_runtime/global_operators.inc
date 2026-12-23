static bool csec_lower_global_operators(const char* tokens, std::string& output) {
    struct Function {
        std::string symbol, name, lhs, rhs, result;
        bool specialized = false;
    };
    struct Value {
        std::string code, type;
    };
    struct Token {
        char kind;
        std::string text;
        std::string emit() const { return kind + (":" + text + "\n"); }
    };
    auto fail = [](const std::string& message) {
        std::fprintf(stderr, "operator: %s\n", message.c_str());
        return false;
    };
    std::vector<Token> raw;
    std::unordered_set<std::string> types;
    for (int i = 0; csec_token_kind_at(tokens, i) != 'E'; ++i) {
        raw.push_back({csec_token_kind_at(tokens, i), csec_token_text_at(tokens, i)});
        if (csec_native_token_is(tokens, i, 'K', "class") || csec_native_token_is(tokens, i, 'K', "struct"))
            types.insert(csec_token_text_at(tokens, i + 1));
    }
    const int count = static_cast<int>(raw.size());
    raw.resize(count + 3, {'E', ""});
    auto is = [&](int i, const char* s) { return raw[i].kind == 'O' && raw[i].text == s; };
    auto groups = builtinOperatorGroups();
    std::unordered_map<std::string, std::string> infix;
    std::unordered_set<std::string> prefix, postfix, symbols;
    std::vector<std::pair<std::string, std::string>> above;
    std::vector<Token> body;
    for (int i = 0; i < count;) {
        const auto& word = raw[i].text;
        if (raw[i].kind == 'I' && word == "precedencegroup" && is(i + 2, "{")) {
            const auto& name = raw[i + 1].text;
            if (groups.count(name)) return fail("duplicate precedence group " + name);
            auto& group = groups[name];
            bool hasAssociativity = false;
            i += 3;
            while (!is(i, "}")) {
                if (i + 2 >= count || !is(i + 1, ":")) return fail("invalid precedence group");
                const auto& attr = raw[i].text;
                const auto& value = raw[i + 2].text;
                if (attr == "higherThan" || attr == "lowerThan") {
                    while (true) {
                        if (i + 2 >= count || raw[i+2].kind != 'I') return fail("expected group name");
                        if (attr == "higherThan") group.lower.insert(raw[i+2].text);
                        else above.emplace_back(raw[i+2].text, name);
                        if (!is(i+3, ",")) break;
                        i += 2;
                    }
                } else if (!hasAssociativity && attr == "associativity" &&
                           (value == "left" || value == "right" || value == "none")) {
                    group.associativity = value;
                    hasAssociativity = true;
                } else return fail("invalid precedence attribute " + attr);
                i += 3;
                if (!is(i, ";")) return fail("expected semicolon");
                ++i;
            }
            ++i;
            continue;
        }
        if (raw[i].kind == 'I' && (word == "infix" || word == "postfix" || word == "prefix") &&
            raw[i + 1].kind == 'K' && raw[i + 1].text == "operator") {
            i += 2;
            std::string symbol;
            while (raw[i].kind == 'O' && !is(i, ":") && !is(i, ";")) symbol += raw[i++].text;
            if (symbol.empty() || !symbols.insert(symbol).second) return fail("invalid operator " + symbol);
            if (word == "infix") {
                if (i + 1 >= count || !is(i, ":") || csec_i32_operator_precedence(symbol.c_str()) || symbol == "**")
                    return fail("invalid infix declaration " + symbol);
                infix[symbol] = raw[i + 1].text;
                i += 2;
            } else (word == "prefix" ? prefix : postfix).insert(symbol);
            if (!is(i, ";")) return fail("expected semicolon");
            ++i;
            continue;
        }
        body.push_back(raw[i++]);
    }
    for (const auto& [hi, lo] : above) {
        if (!groups.count(hi)) return fail("unknown group " + hi);
        groups[hi].lower.insert(lo);
    }
    std::string error;
    if (!resolveOperatorGroups(groups, error)) return fail(error);
    for (const auto& [symbol, group] : infix)
        if (!groups.count(group)) return fail("unknown group " + group);
    std::vector<Token> t;
    std::vector<Function> functions;
    std::vector<Function> members;
    std::string owner;
    std::unordered_map<std::string, std::string> results;
    const int n = static_cast<int>(body.size());
    body.push_back({'E', ""});
    int depth = 0;
    for (int i = 0; i < n; ++i) {
        if (!depth && body[i].kind == 'K' && (body[i].text == "struct" || body[i].text == "class"))
            owner = body[i+1].text;
        if (body[i].kind == 'O') {
            if (body[i].text == "{") ++depth;
            if (body[i].text == "}" && --depth == 0) owner.clear();
            std::string combined = body[i].text;
            for (int j = i + 1; body[j].kind == 'O' && combined.size() < 64; ++j) {
                combined += body[j].text;
                if (symbols.count(combined)) {
                    body[i].text = combined;
                    body[j] = body[i];
                    i = j;
                }
            }
        }
        if (depth == 1 && !owner.empty() && body[i].kind == 'K' && body[i].text == "def" &&
            body[i+1].text == "operator") {
            int open = i+2;
            std::string symbol;
            while (open < n && body[open].kind == 'O' && body[open].text != "(") symbol += body[open++].text;
            if (!symbols.count(symbol) && open+6 < n && body[open].text == "(" &&
                body[open+2].text == ":" && body[open+4].text == ")" && body[open+5].text == ":")
                members.push_back({symbol, {}, owner, body[open+3].text, body[open+6].text});
            if (symbols.count(symbol)) {
                const bool binary = infix.count(symbol) != 0;
                const int close = open + (binary ? 4 : 1);
                if (close+2 >= n || body[open].text != "(" || body[close].text != ")" ||
                    body[close+1].text != ":") return fail("invalid operator method " + symbol);
                Function fn{symbol, "__tess_member_op_" + std::to_string(members.size()), owner,
                    binary ? body[open+3].text : "", body[close+2].text};
                members.push_back(fn);
                t.push_back(body[i]);
                t.push_back({'I', fn.name});
                i = open-1;
                continue;
            }
        }
        const bool specialized = !depth && body[i].kind == 'K' && body[i].text == "template" &&
            i+2 < n && body[i+1].text == "def" && body[i+2].text == "operator";
        if (specialized) ++i;
        if (!depth && body[i].kind == 'K' && body[i].text == "def" && body[i + 1].text == "operator") {
            t.push_back(body[i]);
            i += 2;
            std::string symbol;
            while (body[i].kind == 'O' && body[i].text != "(") symbol += body[i++].text;
            if (i + 4 >= n || body[i].text != "(" || body[i + 2].text != ":") return fail("expected typed operator parameters");
            const bool binary = body[i + 4].text == ",";
            if (binary ? (!csec_i32_operator_precedence(symbol.c_str()) && symbol != "**" && symbol != "@" && !infix.count(symbol)) :
                (!prefix.count(symbol) && !postfix.count(symbol) && symbol != "-" && symbol != "+" &&
                 symbol != "!" && symbol != "~" && symbol != "*")) return fail("invalid operator arity " + symbol);
            const int close = i + (binary ? 8 : 4);
            if (close + 3 >= n || body[close].text != ")" || body[close + 1].text != ":") return fail("expected operator result");
            Function fn{symbol, "__tess_op_" + std::to_string(functions.size()), body[i + 3].text,
                        binary ? body[i + 7].text : "", body[close + 2].text, specialized};
            if (!types.count(fn.lhs) && !types.count(fn.rhs)) return fail("expected a user-defined operand");
            for (const auto& other : functions)
                if (fn.specialized == other.specialized && fn.symbol == other.symbol && fn.lhs == other.lhs && fn.rhs == other.rhs)
                    return fail("duplicate overload " + symbol);
            functions.push_back(fn);
            results[fn.name] = fn.result;
            t.push_back({'I', fn.name});
            for (int j = i; j <= close+2; ++j) {
                t.push_back(body[j]);
                if (body[j].text == "Real" && j > i && body[j-1].text == ":") t.back().text = "Double";
            }
            i = close+2;
            if (body[i+1].text == "=") {
                t.push_back({'O', "{"});
                t.push_back({'K', "return"});
                ++i;
                while (i+1 < n && body[i+1].text != ";" && body[i+1].text != "def" && body[i+1].text != "template" &&
                       body[i+1].text != "class" && body[i+1].text != "struct")
                    t.push_back(body[++i]);
                if (body[i+1].text == ";") ++i;
                t.push_back({'O', ";"});
                t.push_back({'O', "}"});
            }
        } else t.push_back(body[i]);
    }
    if (functions.empty() && groups.size() == 3 && symbols.empty()) return true;
    groups["Shift"].lower.insert("__rank8");
    for (int rank = 8; rank >= 1; --rank) {
        auto& group = groups["__rank" + std::to_string(rank)];
        group.associativity = "left";
        if (rank > 1) group.lower.insert("__rank" + std::to_string(rank - 1));
    }
    if (!resolveOperatorGroups(groups, error)) return fail(error);
    const int limit = static_cast<int>(t.size());
    t.resize(limit + 5, {'E', ""});
    std::unordered_map<std::string, std::string> vars;
    auto op = [&](int i, const char* s) { return t[i].kind == 'O' && t[i].text == s; };
    auto groupOf = [&](const std::string& s) -> std::string {
        if (infix.count(s)) return infix.at(s);
        if (s == "**") return "Multiplication";
        const int rank = csec_i32_operator_precedence(s.c_str());
        if (rank == 11) return "Multiplication";
        if (rank == 10) return "Addition";
        if (rank == 9) return "Shift";
        if (rank > 0) return "__rank" + std::to_string(rank);
        return "";
    };
    auto apply = [&](const std::string& symbol, Value a, Value b, bool post) -> Value {
        if (!error.empty()) return {};
        for (const auto& member : members) {
            if (member.symbol == symbol && member.lhs == a.type && member.rhs == b.type) {
                if (member.name.empty()) return {a.code + "O:" + symbol + "\n" + b.code, member.result};
                return {a.code + "O:.\nI:" + member.name + "\nO:(\n" + b.code + "O:)\n", member.result};
            }
        }
        auto cost = [](const std::string& from, const std::string& to) {
            if (from == to) return 0;
            if (from == "Int" && to == "Long") return 1;
            if (to == "Double" || to == "Real") {
                if (from == "Int") return 2;
                if (from == "Long" || from == "Float") return 1;
            }
            return -1;
        };
        const Function* best = nullptr;
        int bestCost = 0;
        bool ambiguous = false;
        bool recordOperand = false;
        for (const auto& fn : functions) {
            if (fn.symbol != symbol || fn.rhs.empty() != b.code.empty()) continue;
            if ((types.count(a.type) && fn.lhs == a.type) || (types.count(b.type) && fn.rhs == b.type))
                recordOperand = true;
            const int left = cost(a.type, fn.lhs), right = cost(b.type, fn.rhs);
            if (left < 0 || right < 0) continue;
            const int score = 2 * (left + right) + static_cast<int>(fn.specialized);
            if (!best || score < bestCost) {
                best = &fn;
                bestCost = score;
                ambiguous = false;
            } else if (score == bestCost) ambiguous = true;
        }
        if (ambiguous) {
            error = "ambiguous operator " + symbol;
            return {};
        }
        if (best) {
            auto argument = [](const Value& arg, const std::string& type) {
                if (arg.type == type) return arg.code;
                return "I:__tess_widen_" + arg.type + "\nO:(\n" + arg.code + "O:)\n";
            };
            return {"I:" + best->name + "\nO:(\n" + argument(a, best->lhs) +
                (b.code.empty() ? "" : "O:,\n" + argument(b, best->rhs)) + "O:)\n", best->result};
        }
        if (recordOperand || (symbols.count(symbol) && symbol != "~" && symbol != "-" && symbol != "+" && symbol != "!" && symbol != "*"))
            error = "no matching overload " + symbol;
        auto text = "O:" + symbol + "\n";
        if (b.code.empty()) return {post ? a.code + text : text + a.code, a.type};
        return {a.code + text + b.code, a.type};
    };
    auto expression = [&](auto& self, int a, int b, int level) -> Value {
        if (a >= b || !error.empty()) return {};
        if (level > 256) { error = "expression too deep"; return {}; }
        int split = -1, nesting = 0;
        std::string current;
        for (int i = a; i < b; ++i) {
            if (op(i, "(") || op(i, "[")) ++nesting;
            if (op(i, ")") || op(i, "]")) --nesting;
            if (nesting || i == a || i + 1 == b || (t[i].kind != 'O' && t[i].kind != 'K')) continue;
            const auto group = groupOf(t[i].text);
            if (group.empty()) continue;
            if (t[i-1].kind == 'O' && !op(i-1, ")") && !op(i-1, "]") && !postfix.count(t[i-1].text)) continue;
            if (current == group) {
                if (groups[group].associativity == "none") error = "non-associative operator";
                if (groups[group].associativity == "right") continue;
            } else if (!current.empty()) {
                if (groups[group].lower.count(current)) continue;
                if (!groups[current].lower.count(group)) error = "unrelated precedence groups";
            }
            current = group;
            split = i;
        }
        if (split >= 0) {
            auto left = self(self, a, split, level+1);
            auto right = self(self, split+1, b, level+1);
            if (t[split].kind == 'K') return {left.code + t[split].emit() + right.code, "Boolean"};
            return apply(t[split].text, left, right, false);
        }
        if (t[a].kind == 'O' && (prefix.count(t[a].text) || op(a, "-") || op(a, "!") || op(a, "~")))
            return apply(t[a].text, self(self, a+1, b, level+1), {}, false);
        if (t[b-1].kind == 'O' && postfix.count(t[b-1].text))
            return apply(t[b-1].text, self(self, a, b-1, level+1), {}, true);
        Value value;
        if (t[a].kind == 'N') value.type = "Int";
        else if (t[a].kind == 'S') value.type = "String";
        else if (t[a].kind == 'F') value.type = "Double";
        else if (t[a].kind == 'B') value.type = "Boolean";
        else if (t[a].text == "new") value.type = t[a+1].text;
        else if (results.count(t[a].text)) value.type = results.at(t[a].text);
        else if (vars.count(t[a].text)) value.type = vars.at(t[a].text);
        if (op(a+1, ".")) value.type = "Int";
        for (int i = a; i < b; ++i) {
            value.code += t[i].emit();
            if (!op(i, "(")) continue;
            int arg = i+1;
            int parens = 0;
            for (++i; i < b; ++i) {
                if (!parens && (op(i, ",") || op(i, ")"))) {
                    auto part = self(self, arg, i, level+1);
                    if (arg == a+1) value.type = part.type;
                    value.code += part.code + t[i].emit();
                    arg = i+1;
                    if (op(i, ")")) break;
                } else if (op(i, "(")) ++parens;
                else if (op(i, ")")) --parens;
            }
        }
        return value;
    };
    for (int i = 0; i < limit;) {
        if (t[i].kind == 'K' && t[i].text == "def") vars.clear();
        if (t[i].kind == 'I' && op(i+1, ":")) vars[t[i].text] = t[i+2].text;
        const bool assignment = op(i, "=");
        if (!assignment && !(t[i].kind == 'K' && t[i].text == "return") && !op(i, "(")) {
            output += t[i++].emit();
            continue;
        }
        output += t[i++].emit();
        int end = i, parens = 0;
        for (; end < limit; ++end) {
            if (!parens && (op(end, ";") || op(end, "{") || op(end, "}") || op(end, ")") ||
                (t[end].kind == 'K' && t[end].text == "def"))) break;
            if (op(end, "(")) ++parens;
            if (op(end, ")")) --parens;
            if (t[end].kind == 'I' && op(end+1, ":")) vars[t[end].text] = t[end+2].text;
        }
        auto value = expression(expression, i, end, 0);
        if (!error.empty()) return fail(error);
        if (assignment && i >= 3 && (t[i-3].text == "val" || t[i-3].text == "var"))
            vars[t[i-2].text] = value.type;
        output += value.code;
        if (assignment && op(end, "}")) output += "O:;\n";
        i = end;
    }
    output += "E:<eof>\n";
    return true;
}
