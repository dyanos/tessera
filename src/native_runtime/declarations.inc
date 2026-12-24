extern "C++" {
namespace {
struct SelfhostDeclarations {
    struct Type {
        int start, body, end;
        std::string path;
        std::vector<int> fields;
    };

    char* input;
    std::vector<std::string> word;
    std::vector<int> close, parent;
    std::unordered_map<int, Type> types;
    std::unordered_map<int, int> owners, skip, terminators;
    std::unordered_map<std::string, std::string> names;
    std::string error;

    explicit SelfhostDeclarations(char* tokens) : input(tokens) {
        int scope = -1;
        for (int i = 0; csec_token_kind_at(tokens, i) != 'E'; ++i) {
            const auto k = csec_token_kind_at(tokens, i);
            word.emplace_back(k == 'O' || k == 'K' || k == 'I' ? csec_token_text_at(tokens, i) : "");
            close.push_back(i);
            parent.push_back(scope);
            if (word[i] == "{" || word[i] == "(" || word[i] == "[") scope = i;
            if (word[i] == "}" || word[i] == ")" || word[i] == "]") {
                if (scope < 0 || (word[i] == "}" && word[scope] != "{") ||
                    (word[i] == ")" && word[scope] != "(") || (word[i] == "]" && word[scope] != "[")) {
                    error = "unbalanced delimiters";
                    break;
                }
                close[scope] = i;
                scope = parent[scope];
            }
        }
        if (scope >= 0) error = "unbalanced delimiters";
        word.resize(word.size() + 5);
    }

    int next(int i, int end, const std::string& token) const {
        while (i < end && word[i] != token) i = close[i] + 1;
        return i;
    }

    std::string resolve(std::string path, const std::string& name) const {
        for (;;) {
            const auto it = names.find(path.empty() ? name : path + "." + name);
            if (it != names.end()) return it->second;
            if (path.empty()) return "";
            auto pos = path.rfind('.');
            path = pos == std::string::npos ? "" : path.substr(0, pos);
        }
    }

    enum State { dead = 0, empty = 1, full = 2 };
    int flow(int i, int end, const std::string& name, int state, bool repeat = false) {
        while (i < end && error.empty() && state) {
            if ((word[i] == "val" || word[i] == "var") && word[i + 1] == name) return state;
            if (word[i] == "if" || word[i] == "while" || word[i] == "for") {
                const bool loop = word[i] != "if";
                int yes = dead;
                for (;;) {
                    const int body = next(i + 1, end, "{");
                    if (body >= end) return state;
                    flow(i + 1, body, name, state, true);
                    yes |= flow(body + 1, close[body], name, state, loop || repeat);
                    i = close[body] + 1;
                    if (loop || i + 1 >= end || word[i] != "else" || word[i + 1] != "if") break;
                    ++i;
                }
                if (!loop && word[i] == "else" && word[i + 1] == "{" && i + 1 < end) {
                    state = yes | flow(i + 2, close[i + 1], name, state, repeat);
                    i = close[i + 1] + 1;
                } else state |= yes;
                continue;
            }
            if (word[i] == "return") {
                flow(i + 1, next(i + 1, end, ";"), name, state, true);
                return dead;
            }
            if (word[i] == "{") {
                state = flow(i + 1, close[i], name, state, repeat || word[i - 1] == "->");
                i = close[i] + 1;
                continue;
            }
            if (word[i] == name && word[i - 1] != ".") {
                if (word[i + 1] == "+=" || word[i + 1] == "-=" || word[i + 1] == "*=" ||
                    word[i + 1] == "/=" || word[i + 1] == "%=" || word[i + 1] == "++" || word[i + 1] == "--") {
                    error = "cannot modify immutable binding " + name;
                    break;
                }
                if (word[i + 1] == "=") {
                    if (state != empty || repeat) {
                        error = "cannot reassign immutable binding " + name;
                        break;
                    }
                    int stop = next(i + 2, end, ";");
                    flow(i + 2, stop, name, empty, true);
                    state = full;
                    i = stop;
                    continue;
                }
                if (state != full) error = "read before initialization of " + name;
            }
            ++i;
        }
        return state;
    }

    void collect() {
        const int n = static_cast<int>(close.size());
        for (int i = 0; i < n && error.empty(); ++i) {
            const int scope = parent[i];
            if (word[i] == "class" || word[i] == "struct") {
                if (scope != -1 && !owners.count(scope)) continue;
                int body = i + 2;
                while (body < n && word[body] != "{" && word[body] != ";" && word[body] != "class" &&
                       word[body] != "struct" && word[body] != "def") body = close[body] + 1;
                if (body >= n || word[body] != "{" || close[body] == body) continue;
                const auto path = (scope == -1 ? "" : types.at(owners.at(scope)).path + ".") + word[i + 1];
                if (scope != -1 && names.count(path)) { error = "duplicate nested type " + path; return; }
                names[path] = scope == -1 ? path : "__nested_" + std::to_string(i);
                types.emplace(i, Type{i, body, close[body], path, {}});
                owners[body] = i;
            }
            if (word[i] != "val" && word[i] != "var") continue;
            if (word[i + 2] == ";") { error = "expected type or initializer"; return; }
            if (word[i + 2] != ":" || (scope >= 0 && word[scope] != "{")) continue;
            int j = i + 4;
            if (j > n || csec_token_kind_at(input, i + 3) != 'I') continue;
            while (j < n && word[j] == ".") j += 2;
            if (j < n && word[j] == "[") j = close[j] + 1;
            if (j < n && word[j] != ";" && word[j] != "}" && csec_token_kind_at(input, j) != 'K' &&
                csec_token_kind_at(input, j) != 'I') continue;
            if (word[i] == "var" || scope < 0) { error = "initializer required for " + word[i + 1]; return; }
            if (owners.count(scope)) {
                types.at(owners.at(scope)).fields.push_back(i);
                skip[i] = j + (word[j] == ";");
            } else {
                if (word[j] != ";") terminators[j] = i;
                flow(j + (word[j] == ";"), close[scope], word[i + 1], empty);
            }
        }
    }

    std::string receiverType(int receiver) const {
        for (int scope = parent[receiver]; ; scope = parent[scope]) {
            for (int j = receiver - 1; j > scope; --j) {
                if (parent[j] != scope || (word[j] != "var" && word[j] != "val") || word[j + 1] != word[receiver]) continue;
                int start = j + 3;
                if (word[j + 2] == "=" && word[start] == "new") ++start;
                else if (word[j + 2] != ":") return "";
                std::string key = word[start++];
                while (start + 1 < receiver && word[start] == ".") {
                    key += "." + word[start + 1];
                    start += 2;
                }
                int owner = scope;
                while (owner >= 0 && !owners.count(owner)) owner = parent[owner];
                return resolve(owner < 0 ? "" : types.at(owners.at(owner)).path, key);
            }
            if (scope < 0) return "";
        }
    }

    void validateFields() {
        std::unordered_map<std::string, int> arities;
        std::unordered_map<std::string, const Type*> immutable;
        for (const auto& entry : types) {
            const auto& t = entry.second;
            if (t.fields.empty()) continue;
            const int open = t.start + 2;
            int count = static_cast<int>(t.fields.size());
            for (int field : t.fields) {
                const auto& name = word[field + 1];
                if (word[open] == "(") {
                    for (int j = open + 1; j < close[open]; j = close[j] + 1) {
                        if (word[j] == "=") { error = "required field follows a default argument"; return; }
                        if (word[j + 1] == ":") {
                            if (word[j] == name) { error = "duplicate constructor field " + name; return; }
                            if (field == t.fields.front()) ++count;
                        }
                    }
                }
                for (int j = t.body + 1; j < t.end; j = close[j] + 1) {
                    if (j != field && (word[j] == "val" || word[j] == "var") && word[j + 1] == name) {
                        error = "duplicate constructor field " + name;
                        return;
                    }
                }
                for (int j = t.body + 1; j < t.end; ++j) {
                    if (types.count(j)) { j = types.at(j).end; continue; }
                    if (word[j] != name || (word[j - 1] == "." && word[j - 2] != "this")) continue;
                    if (word[j + 1] == "=" || word[j + 1] == "+=" || word[j + 1] == "-=" ||
                        word[j + 1] == "*=" || word[j + 1] == "/=") {
                        error = "cannot reassign immutable field " + name;
                        return;
                    }
                }
            }
            arities[names.at(t.path)] = count;
            immutable[names.at(t.path)] = &t;
        }
        const int n = static_cast<int>(close.size());
        for (int i = 0; i < n && !arities.empty(); ++i) {
            if (word[i + 1] == "." && (word[i + 3] == "=" || word[i + 3] == "+=" || word[i + 3] == "-=" ||
                    word[i + 3] == "*=" || word[i + 3] == "/=" || word[i + 3] == "%=")) {
                const auto receiver = immutable.find(receiverType(i));
                if (receiver != immutable.end()) {
                    for (int field : receiver->second->fields) {
                        if (word[field + 1] != word[i + 2]) continue;
                        error = "cannot reassign immutable field " + word[i + 2];
                        return;
                    }
                }
            }
            if (word[i] != "new") continue;
            int scope = parent[i];
            while (scope >= 0 && !owners.count(scope)) scope = parent[scope];
            const auto path = scope < 0 ? "" : types.at(owners.at(scope)).path;
            int open = i + 2;
            std::string key = word[i + 1];
            while (open + 1 < n && word[open] == ".") {
                key += "." + word[open + 1];
                open += 2;
            }
            const auto found = arities.find(resolve(path, key));
            if (found == arities.end() || word[open] != "(") continue;
            int count = close[open] > open + 1;
            for (int j = open + 1; j < close[open]; j = close[j] + 1) if (word[j] == ",") ++count;
            if (count != found->second) { error = "wrong argument count for " + key; return; }
        }
    }

    void emit(long long out, int i, int end, const std::string& path) {
        auto op = [out](const char* s) { csec_token_builder_append(out, 'O', s); };
        while (i < end) {
            if (terminators.count(i)) op(";");
            if (skip.count(i)) { i = skip.at(i); continue; }
            if (types.count(i)) {
                auto& t = types.at(i);
                if (!path.empty()) { i = t.end + 1; continue; }
                csec_token_builder_append(out, 'K', word[i].c_str());
                csec_token_builder_append(out, 'I', names.at(t.path).c_str());
                i += 2;
                if (!t.fields.empty()) {
                    op("(");
                    bool comma = false;
                    if (word[i] == "(") {
                        comma = close[i] > i + 1;
                        emit(out, i + 1, close[i], t.path);
                        i = close[i] + 1;
                    }
                    for (int field : t.fields) {
                        if (comma) op(",");
                        const int stop = skip.at(field);
                        emit(out, field + 1, stop - (word[stop - 1] == ";"), t.path);
                        comma = true;
                    }
                    op(")");
                }
                emit(out, i, t.end + 1, t.path);
                i = t.end + 1;
                continue;
            }
            const char kind = csec_token_kind_at(input, i);
            if (kind == 'I' && i > 0 && (word[i - 1] == "new" || word[i - 1] == ":" ||
                    word[i - 1] == "extends" || word[i - 1] == "[" || word[i - 1] == "<")) {
                std::string key = word[i];
                while (i + 2 < end && word[i + 1] == "." && !resolve(path, key + "." + word[i + 2]).empty()) {
                    key += "." + word[i + 2];
                    i += 2;
                }
                auto found = resolve(path, key);
                if (!found.empty()) {
                    csec_token_builder_append(out, 'I', found.c_str());
                    ++i;
                    continue;
                }
            }
            csec_token_builder_append(out, kind, csec_token_text_at(input, i++));
        }
    }
};
}
}

char* csec_prepare_declarations(char* tokens) {
    if (!tokens || !*tokens) return tokens;
    SelfhostDeclarations pass(tokens);
    pass.collect();
    if (pass.error.empty() && !pass.skip.empty()) pass.validateFields();
    if (!pass.error.empty()) {
        std::fprintf(stderr, "Type error: %s\n", pass.error.c_str());
        clearTokenCachesFor(tokens);
        tokens[0] = 0;
        return tokens;
    }
    bool rewrite = !pass.skip.empty() || !pass.terminators.empty();
    for (const auto& item : pass.types) if (pass.parent[item.first] >= 0) rewrite = true;
    if (!rewrite) return tokens;
    auto out = csec_token_builder_new();
    const int end = static_cast<int>(pass.close.size());
    for (int i = end - 1; i >= 0; --i) {
        if (pass.types.count(i) && pass.parent[i] >= 0) pass.emit(out, i, pass.types.at(i).end + 1, "");
    }
    pass.emit(out, 0, end, "");
    csec_token_builder_append(out, 'E', "<eof>");
    csec_token_buffer_release(tokens);
    return csec_token_builder_finish(out);
}
