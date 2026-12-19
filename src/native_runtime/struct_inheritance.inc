static bool csec_lower_structs(const char* tokens, std::string& output) {
    struct Param {
        std::string type;
        std::string value;
    };
    struct Record {
        int end = 0;
        std::string parent;
        bool explicitArgs = false;
        std::vector<std::string> order;
        std::unordered_map<std::string, Param> params;
        std::unordered_map<std::string, std::string> args;
        std::unordered_map<std::string, bool> members;
        std::unordered_map<std::string, bool> bound;
        std::string body;
        int state = 0;
    };
    std::unordered_map<std::string, Record> records;
    std::unordered_map<std::string, std::unordered_map<std::string, int>> enums;
    std::unordered_map<int, int> skip;
    auto kind = [&](int i) { return csec_token_kind_at(tokens, i); };
    auto text = [&](int i) { return std::string(csec_token_text_at(tokens, i)); };
    auto op = [&](int i, const char* s) { return csec_native_token_is(tokens, i, 'O', s); };
    auto kw = [&](int i, const char* s) { return csec_native_token_is(tokens, i, 'K', s); };
    auto fail = [](const std::string& message) {
        std::fprintf(stderr, "struct inheritance: %s\n", message.c_str());
        return false;
    };
    for (int i = 0; kind(i) != 'E'; ++i) {
        if (!kw(i, "enum") || kind(i + 1) != 'I' || !op(i + 2, "{")) continue;
        auto& variants = enums[text(i + 1)];
        int j = i + 3;
        while (kind(j) == 'I') {
            const int tag = static_cast<int>(variants.size());
            variants.emplace(text(j++), tag);
            if (!op(j, ",")) break;
            ++j;
        }
        if (!op(j, "}")) return fail("only fieldless enum tags are supported");
        skip[i] = j + 1;
    }
    auto emit = [&](int& i) -> std::string {
        const auto found = enums.find(text(i));
        if (kind(i) == 'I' && found != enums.end()) {
            if (op(i + 1, ".") && found->second.count(text(i + 2))) {
                i += 2;
                return "N:" + std::to_string(found->second.at(text(i))) + "\n";
            }
            if (i > 0 && op(i - 1, ":")) return "I:Int\n";
        }
        return std::string(1, kind(i)) + ":" + text(i) + "\n";
    };
    for (int i = 0; kind(i) != 'E'; ++i) {
        if (!kw(i, "struct")) continue;
        const auto name = text(i + 1);
        if (kind(i + 1) != 'I' || records.count(name)) return fail("invalid or duplicate struct " + name);
        auto& rec = records[name];
        int j = i + 2;
        auto list = [&](bool args) {
            if (!op(j, "(")) return true;
            ++j;
            while (!op(j, ")")) {
                if (!args && (kw(j, "var") || kw(j, "val"))) ++j;
                if (kind(j) != 'I') return false;
                auto field = text(j++);
                if (!args) {
                    if (!op(j, ":") || kind(j + 1) != 'I' || rec.params.count(field)) return false;
                    rec.params[field].type = text(j + 1);
                    rec.order.push_back(field);
                    j += 2;
                }
                if (args || op(j, "=")) {
                    if (!op(j, "=") || kind(j + 1) == 'E' || rec.args.count(field)) return false;
                    ++j;
                    std::string val;
                    if (op(j, "-") && kind(j + 1) == 'N') {
                        val = "N:-" + text(j + 1) + "\n";
                        ++j;
                    } else if (kind(j) == 'I' && enums.count(text(j)) && op(j + 1, ".")) {
                        const auto type = text(j);
                        if (!enums.at(type).count(text(j + 2))) return false;
                        val = "E:" + type + "\n" + emit(j);
                    } else val = emit(j);
                    ++j;
                    if (args) rec.args.emplace(field, val);
                    else rec.params[field].value = val;
                }
                if (!op(j, ",")) break;
                ++j;
            }
            if (!op(j, ")")) return false;
            ++j;
            return true;
        };
        if (!list(false)) return fail("invalid parameters of " + name);
        skip[i] = j;
        if (kw(j, "extends")) {
            if (kind(j + 1) != 'I') return fail("missing parent of " + name);
            rec.parent = text(j + 1);
            j += 2;
            rec.explicitArgs = op(j, "(");
            if (!list(true)) return fail("expected unique named arguments for " + name);
        }
        if (op(j, "{")) {
            int depth = 1;
            for (++j; depth; ++j) {
                if (kind(j) == 'E') return fail("unterminated body of " + name);
                if (op(j, "{")) ++depth;
                if (op(j, "}")) --depth;
                if (!depth) break;
                if (depth == 1 && (kw(j, "def") || kw(j, "val") || kw(j, "var"))) rec.members[text(j + 1)] = true;
                rec.body += emit(j);
            }
            ++j;
        }
        if (op(j, ";")) ++j;
        rec.end = j;
        i = j - 1;
    }
    auto resolve = [&](auto& self, Record& rec) -> bool {
        if (rec.state == 2 || rec.parent.empty()) return true;
        if (rec.state == 1) return fail("cyclic inheritance through " + rec.parent);
        rec.state = 1;
        if (!records.count(rec.parent)) return fail("unknown parent struct " + rec.parent);
        auto& base = records.at(rec.parent);
        if (!self(self, base)) return false;
        rec.bound = base.bound;
        for (const auto& arg : rec.args)
            if (!base.params.count(arg.first)) return fail("unknown parent argument " + arg.first);
        for (const auto& member : base.members) {
            if (rec.members.count(member.first) || rec.params.count(member.first)) return fail("inherited member conflict " + member.first);
            rec.members.emplace(member);
        }
        std::string fixed;
        for (const auto& key : base.order) {
            const auto& type = base.params.at(key).type;
            std::string value = base.params.at(key).value;
            if (rec.args.count(key)) value = rec.args.at(key);
            else if (!rec.explicitArgs && rec.params.count(key)) value = "I:" + key + "\n";
            if (rec.members.count(key)) return fail("inherited field conflict " + key);
            if (value.empty()) return fail("missing argument " + key);
            if (value[0] == 'I') {
                auto param = value.substr(2, value.size() - 3);
                if (!rec.params.count(param) || rec.params.at(param).type != type) return fail("invalid parameter " + param);
                if (param == key) continue;
            } else if (value[0] == 'E' && value.find("E:" + type + "\n") == 0) {
                value.erase(0, type.size() + 3);
            } else if (!((value[0] == 'N' && type == "Int") ||
                         (value[0] == 'S' && type == "String") || (value[0] == 'B' && type == "Boolean"))) {
                return fail("invalid constant for " + key);
            }
            if (rec.params.count(key)) return fail("cannot redeclare " + key);
            fixed += "K:val\nI:" + key + "\nO::\nI:" + (enums.count(type) ? "Int" : type) + "\nO:=\n" + value + "O:;\n";
            rec.members[key] = true;
            rec.bound[key] = true;
        }
        rec.body = fixed + base.body + rec.body;
        rec.state = 2;
        return true;
    };
    for (auto& entry : records) if (!resolve(resolve, entry.second)) return false;
    std::unordered_map<int, std::string> locals;
    for (int i = 0; kind(i) != 'E';) {
        if (kw(i, "struct")) {
            const Record& rec = records.at(text(i + 1));
            const int end = skip.at(i);
            for (; i < end; ++i) output += emit(i);
            output += "O:{\n" + rec.body + "O:}\n";
            i = rec.end;
        } else if (skip.count(i)) {
            i = skip.at(i);
        } else {
            if (kw(i, "extends") && records.count(text(i + 1))) return fail("a class cannot extend a struct");
            if (kw(i, "new") && records.count(text(i + 1))) {
                const auto name = text(i + 1);
                if (i >= 3 && op(i - 1, "=") && (kw(i - 3, "val") || kw(i - 3, "var"))) locals[i - 3] = name;
                if (i >= 5 && op(i - 1, "=") && op(i - 3, ":") && records.count(text(i - 2))) {
                    if (text(i - 2) != name) return fail("implicit struct conversion");
                    locals[i - 5] = name;
                }
                if (i >= 2 && op(i - 1, "(") && kind(i - 2) == 'I') {
                    const int fn = csec_top_level_function_declaration(tokens, text(i - 2).c_str());
                    if (fn >= 0) {
                        const auto params = csec_function_params(tokens, fn);
                        if (!params.empty() && records.count(params[0].second) && params[0].second != name)
                            return fail("implicit struct conversion");
                    }
                }
            }
            if (kind(i) == 'I' && op(i + 1, ".") && (op(i + 3, "=") || text(i + 2) == "copy")) {
                const auto receiver = text(i);
                const int local = csec_find_visible_local(tokens, i, receiver.c_str());
                if (locals.count(local)) {
                    const auto name = locals.at(local);
                    const auto& rec = records.at(name);
                    if (op(i + 3, "=") && rec.bound.count(text(i + 2))) return fail("read-only inherited field " + text(i + 2));
                    if (op(i + 3, "(") && !rec.members.count("copy")) {
                        std::unordered_map<std::string, std::string> args;
                        int j = i + 4;
                        while (!op(j, ")")) {
                            auto key = text(j);
                            if (!rec.params.count(key) || args.count(key) || !op(j + 1, "=")) return fail("invalid copy argument " + key);
                            j += 2;
                            int depth = 0;
                            for (; depth || (!op(j, ",") && !op(j, ")")); ++j) {
                                if (kind(j) == 'E') return fail("unterminated copy");
                                if (op(j, "(")) ++depth;
                                if (op(j, ")")) --depth;
                                args[key] += emit(j);
                            }
                            if (!args.count(key)) return fail("missing copy argument " + key);
                            if (op(j, ",")) ++j;
                        }
                        if (i >= 3 && op(i - 1, "=") && (kw(i - 3, "val") || kw(i - 3, "var"))) locals[i - 3] = name;
                        output += "K:new\nI:" + name + "\nO:(\n";
                        for (const auto& key : rec.order) {
                            if (key != rec.order.front()) output += "O:,\n";
                            output += args.count(key) ? args.at(key) : "I:" + receiver + "\nO:.\nI:" + key + "\n";
                        }
                        output += "O:)\n";
                        i = j + 1;
                        continue;
                    }
                }
            }
            output += emit(i);
            ++i;
        }
    }
    output += "E:<eof>\n";
    return true;
}
