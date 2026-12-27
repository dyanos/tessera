    void checkMacroRules(int open) {
        int end = close[open];
        if (end == open + 1) { error = "macro has no rules"; return; }
        for (int i = open + 1; i < end;) {
            if (word[i] != "(" && word[i] != "[" && word[i] != "{") {
                error = "expected delimited macro pattern";
                return;
            }
            int body = close[i] + 2;
            if (word[body - 1] != "=>") { error = "expected '=>' after macro pattern"; return; }
            if (body >= end || close[body] <= body) { error = "expected macro body"; return; }
            std::unordered_map<std::string, std::string> captures;
            for (int j = i + 1; j < close[body]; ++j) {
                if (word[j] != "$") continue;
                const auto& name = word[++j];
                if (name == "$") continue;
                if (name == "(") {
                    int op = close[j] + 1;
                    auto repeat = [&](int k) { return word[k] == "*" || word[k] == "+" || word[k] == "?"; };
                    if (!repeat(op) && !repeat(op + 1)) { error = "missing macro repetition operator"; return; }
                    continue;
                }
                if (j < body) {
                    if (word[j + 1] != ":") { error = "missing fragment kind for $" + name; return; }
                    auto& kind = word[j + 2];
                    if (kind != "ident" && kind != "expr" && kind != "ty" && kind != "pat" &&
                        kind != "stmt" && kind != "block" && kind != "item" && kind != "literal" && kind != "tt") {
                        error = "unknown fragment kind " + kind;
                        return;
                    }
                    if (!captures.emplace(name, kind).second) { error = "duplicate metavariable $" + name; return; }
                    if (kind == "expr" && word[j + 3] == "+") { error = "expr may not be followed by '+'"; return; }
                } else if (!captures.count(name)) {
                    error = "unknown metavariable $" + name;
                    return;
                }
            }
            i = close[body] + 1;
            if (word[i] == ";") ++i;
        }
    }

    void checkNumericToken(int i) {
        std::string text = csec_token_text_at(input, i);
        if (text.size() < 2) return;
        const char* digits = nullptr;
        if (text[0] == '0') {
            if (text[1] == 'x' || text[1] == 'X') digits = "0123456789abcdefABCDEF";
            if (text[1] == 'b' || text[1] == 'B') digits = "01";
            if (text[1] == 'o' || text[1] == 'O') digits = "01234567";
        }
        if (digits) {
            if (text.size() == 2 || text.find_first_not_of(digits, 2) != std::string::npos)
                error = "invalid base-prefixed literal " + text;
        } else if ((text.back() == 'e' || text.back() == 'E') && word[i + 1] != "(" &&
                   !((word[i + 1] == "-" || word[i + 1] == "+") && csec_token_kind_at(input, i + 2) == 'N')) {
            error = "expected digits in exponent";
        }
    }

    void checkFixedLiteral(int i, int n) {
        if (word[i + 2] != ":" || word[i + 4] != "=") return;
        const auto& type = word[i + 3];
        bool uns = type.compare(0, 2, "ui") == 0;
        if (!uns && (type.empty() || type.front() != 'i')) return;
        int width = 0;
        for (size_t pos = uns ? 2 : 1; pos < type.size(); ++pos) {
            if (type[pos] < '0' || type[pos] > '9' || width > 1024) return;
            width = width * 10 + type[pos] - '0';
        }
        if (width < 8 || width > 1024 || (width & (width - 1))) return;
        bool negative = word[i + 5] == "-";
        int at = i + 5 + negative;
        if (at >= n || csec_token_kind_at(input, at) != 'N' || word[at + 1] != ";") return;
        std::string digits = csec_token_text_at(input, at);
        if (digits.empty() || digits[0] == '0' || digits.find_first_not_of("0123456789") != std::string::npos) return;
        std::string limit = "1";
        for (int bit = 0; bit < width - !uns; ++bit) {
            int carry = 0;
            for (auto d = limit.rbegin(); d != limit.rend(); ++d) {
                int value = (*d - '0') * 2 + carry;
                *d = static_cast<char>('0' + value % 10);
                carry = value / 10;
            }
            if (carry) limit.insert(limit.begin(), '1');
        }
        if ((uns && negative) || digits.size() > limit.size() ||
            (digits.size() == limit.size() && (digits > limit || (!negative && digits == limit))))
            error = "literal is outside the range of " + type;
    }

    void checkLocalStorage(int i, int n) {
        if (parent[i] < 0 || word[parent[i]] != "{" || i + 3 >= n) return;
        const int end = close[parent[i]];
        int equal = i + 2;
        if (word[equal] == ":") {
            while (equal < end && word[equal] != ";" && word[equal] != "=" && word[equal] != "def")
                equal = close[equal] + 1;
        }
        if (equal >= end || word[equal] != "=") return;
        int init = equal + 1;
        bool stack = word[init] == "Tensor" && word[init + 1] == "<";
        bool borrowed = word[init] == "&";
        bool owning = word[init] == "new" || (word[i + 2] == ":" && word[i + 3] == "box");
        bool shared = word[init] == "Shared" && word[init + 1] == "(";
        bool immutable = word[i] == "val";
        if (!stack && !borrowed && !owning && !shared && !immutable) return;
        int first = next(init, end, ";") + 1;
        if (first >= end) return;
        int rank = 0;
        int source = init + 1 + (word[init + 1] == "mut");
        if (borrowed && word[source + 1] == "[") {
            int stop = close[source + 1];
            for (int axis = source + 2; axis < stop;) {
                int last = next(axis, stop, ",");
                if (next(axis, last, ":") < last) ++rank;
                axis = last + 1;
            }
        }
        const auto& name = word[i + 1];
        int moved = -1;
        for (int j = first; j < end && error.empty(); ++j) {
            if (word[j] == "def") return;
            if ((word[j] == "val" || word[j] == "var") && word[j + 1] == name) return;
            if (word[j - 1] == ".") continue;
            if (borrowed && word[j] == "await") {
                error = "borrow held across await";
                return;
            }
            if (borrowed && word[j] == word[source] && word[j - 2] == "&" && word[j - 1] == "mut") {
                error = "mutable borrow conflicts with existing borrow";
                return;
            }
            bool local = word[j] == name;
            if (!local && !(rank && word[j] == word[source])) continue;
            if (immutable && word[j - 2] == "&" && word[j - 1] == "mut") error = "cannot mutably borrow " + name;
            if (shared && word[j + 1] == "=" && parent[j] == parent[i]) error = "cannot reassign Shared handle";
            if (owning && word[j - 2] == "return" && word[j - 1] == "&") error = "cannot return local reference";
            if (owning && word[j - 1] == "return" && word[j + 1] == "," &&
                (word[j + 2] == name || (word[j + 2] == "&" && word[j + 3] == name)))
                error = "duplicate transfer of " + name;
            bool release = word[j - 1] == "(" && word[j - 2] == "free";
            bool move = word[j - 1] == "<-" && (word[j - 2] == "=" || word[j - 2] == "(" || word[j - 2] == ",");
            if (local && moved >= 0) {
                if (word[j + 1] == "=") moved = -1;
                else error = "use after transfer of " + name;
            }
            if ((stack || rank) && (release || move)) error = "cannot transfer borrowed or stack tensor storage";
            if ((stack || rank) && local && (word[j - 1] == "return" || j + 1 == end) &&
                (word[j + 1] == ";" || word[j + 1] == "}")) error = "tensor storage cannot escape local scope";
            if (rank && word[j + 1] == "[") {
                int stop = close[j + 1];
                if (write(stop + 1)) error = "cannot modify borrowed tensor storage";
                int count = 1;
                for (int k = j + 2; k < stop; k = close[k] + 1)
                    if (word[k] == ",") ++count;
                if (local && count != rank) error = "incorrect tensor view index rank";
            }
            if (local && owning && (move || release)) {
                int scope = parent[j];
                if (scope >= 0 && word[scope] == "(") scope = parent[scope];
                if (scope == parent[i]) moved = j;
            }
        }
    }

    void checkLoopControl(int i) {
        for (int scope = parent[i]; scope >= 0; scope = parent[scope]) {
            if (word[scope] != "{") continue;
            for (int j = scope - 1; j >= 0; --j) {
                if (word[j] == "for" || word[j] == "while") return;
                if (word[j] == "{" || word[j] == ";" || word[j] == "}" || word[j] == "def") break;
            }
        }
        error = word[i] + " outside loop";
    }

    void checkInterfaces() {
        std::unordered_map<std::string, int> interfaces;
        const int n = static_cast<int>(close.size());
        for (int i = 0; i < n; i = close[i] + 1)
            if (word[i] == "interface" && word[i + 2] == "{") interfaces[word[i + 1]] = i + 2;
        if (interfaces.empty()) return;
        for (const auto& entry : types) {
            const auto& type = entry.second;
            int implement = next(type.start, type.body, "implements");
            if (implement >= type.body || next(type.start, implement, "extends") < implement) continue;
            for (int j = implement + 1; j < type.body; ++j) {
                auto found = interfaces.find(word[j]);
                if (found == interfaces.end()) continue;
                int open = found->second;
                for (int k = open + 1; k < close[open]; k = close[k] + 1) {
                    if (word[k] != "def" || word[k + 2] != "(") continue;
                    int result = close[k + 2] + 1;
                    if (word[result] != ":" || word[result + 2] != ";") continue;
                    bool present = false, compatible = false;
                    for (int m = type.body + 1; m < type.end; m = close[m] + 1) {
                        if (word[m] != "def" || word[m + 1] != word[k + 1] || word[m + 2] != "(") continue;
                        present = true;
                        int actual = close[m + 2] + 1;
                        if (word[actual] != ":" || word[actual + 1] == word[result + 1]) compatible = true;
                    }
                    if (!compatible) {
                        error = type.path + (present ? " has incompatible return type for " : " must implement ") + word[k + 1];
                        return;
                    }
                }
            }
        }
    }

    char literalKind(int i) const {
        char kind = csec_token_kind_at(input, i);
        if (kind == 'S' || kind == 'B' || kind == 'C') return kind;
        if (kind == 'N' || kind == 'F') return 'N';
        return 0;
    }

    void checkCollection(int id, int open) {
        int end = close[open];
        if (end == open + 1) { error = "cannot infer type for empty collection"; return; }
        bool dictionary = next(open + 1, end, ":") < next(open + 1, end, ",");
        bool owned = false;
        char key = 0, value = 0;
        auto unify = [&](char& type, int first, int stop) {
            if (first + 1 != stop) return;
            char kind = literalKind(first);
            if (!kind) return;
            if (type && type != kind) error = "incompatible collection literal types";
            type = kind;
        };
        for (int j = open + 1; j < end && error.empty();) {
            int stop = next(j, end, ",");
            if (next(j, stop, ";") < stop) return;
            int colon = next(j, stop, ":");
            if (dictionary != (colon < stop)) { error = "expected dictionary entry"; return; }
            unify(key, j, colon);
            if (dictionary) {
                unify(value, colon + 1, stop);
                if (word[colon + 1] == "new") owned = true;
            }
            j = stop + 1;
        }
        if (!dictionary || parent[id] < 0) return;
        for (int j = end + 1; j < close[parent[id]]; ++j) {
            if (word[j] != word[id]) continue;
            if (word[j - 1] == "val" || word[j - 1] == "var") break;
            if (word[j - 1] == ".") continue;
            if (word[j + 1] == "[" && word[j + 3] == "]") unify(key, j + 2, j + 3);
            if (owned && word[j + 1] == "." && word[j + 2] == "copy")
                error = "cannot copy dictionary with owned values";
        }
    }

    void checkCall(int call, int declaration) {
        std::vector<std::string> names;
        std::vector<bool> required;
        int open = declaration + 2;
        for (int i = open + 1; i < close[open];) {
            if (word[i + 1] != ":") return;
            int stop = next(i, close[open], ",");
            if (next(i, stop, "<") < stop) return;
            names.push_back(word[i]);
            required.push_back(next(i, stop, "=") == stop);
            i = stop + 1;
        }
        int end = close[call + 1];
        bool named = false;
        size_t position = 0;
        for (int i = call + 2; i < end;) {
            int stop = next(i, end, ",");
            if (csec_token_kind_at(input, i) == 'I' && word[i + 1] == "=") {
                named = true;
                size_t k = 0;
                while (k < names.size() && names[k] != word[i]) ++k;
                if (k == names.size()) { error = "unknown named argument " + word[i]; return; }
                required[k] = false;
            } else if (position < names.size()) required[position++] = false;
            i = stop + 1;
        }
        if (named) {
            for (size_t i = 0; i < required.size(); ++i)
                if (required[i]) { error = "missing required argument " + names[i]; return; }
        }
    }

    void checkDefaults(int declaration) {
        std::unordered_map<std::string, bool> params;
        const int end = close[declaration + 2];
        for (int j = declaration + 3; j < end;) {
            if (word[j + 1] != ":") return;
            params[word[j]] = true;
            int stop = next(j, end, ",");
            int eq = next(j, stop, "=");
            if (eq + 2 == stop && params.count(word[eq + 1])) error = "default refers to a parameter";
            if (eq + 2 < stop && word[eq + 1] == word[declaration + 1] && word[eq + 2] == "(")
                error = "recursive default argument";
            j = stop + 1;
        }
    }

    void checkSource() {
        std::unordered_map<std::string, int> macros;
        const int n = static_cast<int>(close.size());
        std::unordered_map<std::string, std::string> resultTypes;
        std::unordered_map<std::string, bool> classes;
        std::unordered_map<std::string, int> functions;
        std::unordered_map<std::string, bool> workers;
        std::unordered_map<std::string, int> variants;
        std::unordered_map<std::string, int> variantArity;
        for (int i = 0; i < n; i = close[i] + 1) {
            if (word[i] == "enum" && word[i + 2] == "{") {
                int end = close[i + 2];
                for (int j = i + 3; j < end && word[j] != "def"; j = close[j] + 1) {
                    if (j != i + 3 && word[j - 1] != "," && word[j - 1] != ";") continue;
                    ++variants[word[j]];
                    int count = 0;
                    if (word[j + 1] == "(")
                        for (int k = j + 2; k < close[j + 1]; k = close[k] + 1)
                            if (word[k] == ":") ++count;
                    variantArity[word[i + 1] + "." + word[j]] = count;
                }
            }
            if (word[i] == "class" && word[i + 2] == "(") classes.emplace(word[i + 1], true);
            if (word[i] != "def" || word[i + 2] != "(") continue;
            if (i >= 4 && word[i - 4] == "[@" && word[i - 3] == "Intrinsic" &&
                word[i - 1] == "external" && (word[i + 1] == "spawn" || word[i + 1] == "threadStart"))
                workers.emplace(word[i + 1], true);
            if (!functions.emplace(word[i + 1], i).second) functions[word[i + 1]] = -1;
            checkDefaults(i);
            int result = close[i + 2] + 1;
            if (word[result] == ":") resultTypes[word[i + 1]] = word[result + 1];
        }
        bool async = false;
        for (int i = 0; i < n && error.empty(); ++i) {
            const auto& token = word[i];
            const auto& after = word[i + 1];
            const auto& second = word[i + 2];
            if (token == "unsafe" && (after == "region" || after == "access"))
                error = "absolute memory requires the LLVM AOT compiler driver";
            if (workers.count(token) && after == "(" && (i == 0 || (word[i-1] != "def" && word[i-1] != "."))) {
                const int end = close[i + 1];
                if (second == "[") {
                    const int params = close[i + 2] + 1;
                    if (word[i + 3] == "&") error = token + "() lambda may not capture by reference";
                    else if (params >= end || word[params] != "(" || close[params] != params + 1)
                        error = token + "() lambda must take no parameters";
                } else {
                    auto fn = functions.find(second);
                    if (end != i + 3 || fn == functions.end() || (fn->second >= 0 && close[fn->second + 2] != fn->second + 3))
                        error = token + "() requires a zero-argument function or lambda literal";
                }
                if (!error.empty()) return;
            }
            if (token.empty()) {
                char kind = csec_token_kind_at(input, i);
                if (kind == 'N' || kind == 'F') checkNumericToken(i);
                continue;
            }
            if (token == "macro" && second == "{" && parent[i] < 0 && (i == 0 || word[i - 1] != "import")) {
                if (!macros.emplace(after, i).second) { error = "duplicate macro " + after; return; }
                checkMacroRules(i + 2);
                i = close[i + 2];
                continue;
            }
            if (after == "!" && csec_token_kind_at(input, i) == 'I' &&
                i + 2 < n && close[i + 2] > i + 2) {
                int end = close[i + 2];
                if ((token == "file" || token == "line" || token == "column") && end != i + 3)
                    error = token + "! takes no arguments";
                if (token == "compile_error")
                    error = end == i + 4 && csec_token_kind_at(input, i + 3) == 'S' ?
                        csec_token_text_at(input, i + 3) : "compile_error! expects one string";
                if (token == "concat") {
                    for (int j = i + 3; j < end; ++j) {
                        if ((j - i) % 2 == 0 ? word[j] != "," : !word[j].empty()) {
                            error = "concat! takes literals";
                            break;
                        }
                    }
                }
                i = end;
                continue;
            }
            if (after == "(" && i && word[i - 1] != "." && word[i - 1] != "def") {
                auto function = functions.find(token);
                if (function != functions.end() && function->second >= 0) checkCall(i, function->second);
            }
            if (after == "." && word[i + 3] == "(") {
                auto variant = variantArity.find(token + "." + second);
                if (variant != variantArity.end()) {
                    int end = close[i + 3], count = 0;
                    for (int j = i + 4; j < end; j = next(j, end, ",") + 1) ++count;
                    if (count != variant->second) error = "wrong argument count for " + second;
                }
            }
            if (token == "def" && after == "(") error = "expected function name";
            if (token == "Shared" && after == "(" && second == "new" && classes.count(word[i + 3]))
                error = "Shared cannot hold an owned class value";
            if (token == "def") async = i && word[i - 1] == "async";
            if (token == "await" && !async && second == "(" && resultTypes.count(after) &&
                resultTypes.at(after) != "Future") error = "await requires an async function or a Future";
            if ((token == "break" || token == "continue") && (after == ";" || after == "}")) checkLoopControl(i);
            if ((token == "async" || token == "go") && after != "def" && csec_token_kind_at(input, i + 1) == 'I' &&
                (!i || word[i - 1] != ".")) {
                if (second == ";") error = token + " requires a function call";
                if (second == "(") {
                    for (int j = i + 3; j < close[i + 2]; j = close[j] + 1)
                        if (word[j] == "&" && (j == i + 3 || word[j - 1] == ",")) error = "tasks cannot take borrows";
                }
            }
            if (token == "val" || token == "var") {
                if (parent[i] < 0 && second == ":" && word[i + 3] == "box") error = "owned global is not allowed";
                if (second == "=" && word[i + 3] == "{") checkCollection(i + 1, i + 3);
                if (second == "=" && word[i + 3] == "None" && parent[i] >= 0 &&
                    (word[i + 4] == ";" || word[i + 4] == "match")) {
                    int limit = close[parent[i]];
                    int use = i + 4;
                    while (use < limit && word[use] != after) ++use;
                    if (use == limit) error = "cannot infer type argument of Option.None";
                }
                if (second == "=" && word[i + 4] == ";" && variants.count(word[i + 3]) &&
                    variants.at(word[i + 3]) > 1) error = "ambiguous enum variant " + word[i + 3];
                if (i + 10 < n && second == ":" && word[i + 3] == "Option" && word[i + 4] == "<" &&
                    word[i + 6] == ">" && word[i + 7] == "=" && word[i + 8] == "Some" && word[i + 9] == "(") {
                    if (word[i + 11] == "=") error = "enum payload arguments must be positional";
                    if (word[i + 5] == "Int" && word[i + 11] == ")" && literalKind(i + 10) == 'S')
                        error = "expected Int payload";
                }
                checkFixedLiteral(i, n);
                checkLocalStorage(i, n);
            }
            if (token == ".." && (csec_token_kind_at(input, i + 1) == 'F' ||
                (i > 0 && csec_token_kind_at(input, i - 1) == 'F'))) error = "range bounds must be integers";
            if (token == "external" && after == "import") error = "external import is invalid";
            if (token == "unsafe" && (after == "class" || after == "struct")) error = "expected unsafe function or block";
            if (token == ":" && after == "*") error = "raw pointer requires unsafe";
            if ((token == "val" || token == "var") && (after == "inline" || after == "null"))
                error = "reserved name " + after;
            if ((token == "val" || token == "var") && second == "," && i + 3 < n && word[i + 3] != "val" &&
                parent[i] >= 0 && word[parent[i]] == "{") error = "declaration needs an initializer";
            if (token == "null" && i > 0 && word[i - 1] == "=") error = "null is not a literal";
            if ((token == "." || token == "<" || token == "=" || token == "+" || token == "-" ||
                 token == ".." || token == "and" || token == "or" ||
                 ((token == "inner" || token == "outer" || token == "tensor") && i > 0 &&
                  (csec_token_kind_at(input, i - 1) == 'I' || word[i - 1] == "]" || word[i - 1] == ")"))) &&
                 (after == ";" || after == ")" || after == "]" || after == "return") &&
                 !(i && word[i - 1] == "[" && token == "=" && after == "]") &&
                 !(i && (word[i - 1] == "operator" || word[i - 1] == ".")))
                error = "expected operand after " + token;
            if (token == "return" && after == "}") error = "expected return expression or semicolon";
            if (token == "for" && after == "(" && second != "(" && word[i + 3] == "in")
                error = "for requires '<-'";
            if (token == "template" && after == "<" && (word[i + 3] == ">" || second == "Float" || second == "Double"))
                error = "invalid template parameter kind";
            if (token == "Array" && after == "[" && next(i + 2, close[i + 1], ",") < close[i + 1])
                error = "Array requires one element type";
            if (token == "[" && i > 0 && csec_token_kind_at(input, i - 1) == 'I' &&
                (after == "," || word[close[i] - 1] == "," ||
                 (after == "]" && i > 1 && word[i - 2] != "new" && word[i - 2] != ":")))
                error = "missing index expression";
            if (token == "Tensor" && after == "<") {
                int end = next(i + 2, n, ">");
                if (end < n && word[end - 1] == ",") error = "missing tensor extent";
            }
            if ((token == "reduce" || token == "preduce") && after == "(" && (!i || word[i - 1] != ".")) {
                int end = close[i + 1];
                int arrow = next(i + 2, end, "<-");
                if (arrow < end) {
                    if (next(arrow + 1, end, ",") == end) error = "missing initial reduction value";
                    if (token == "preduce" && (second == "gpu" || second == "openmp")) error = "reserved reduction backend";
                    if (token == "preduce" && (second == "cpu" || second == "simd") && arrow < i + 7)
                        error = "missing reduction accumulator";
                }
            }
            if (token == "parallelizable" && after == token) error = "duplicate parallelizable";
            if (token == "effects" && after == "{") {
                std::unordered_map<std::string, bool> effects;
                for (int j = i + 2; j < close[i + 1]; ++j)
                    if (word[j] != "," && !effects.emplace(word[j], true).second) error = "duplicate effect " + word[j];
                if (word[close[i + 1] + 1] == ";") error = "effects require a function body";
            }
        }
    }
