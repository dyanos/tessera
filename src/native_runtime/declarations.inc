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
            if (k == 'I') identifiers.emplace(word.back(), true);
            close.push_back(i);
            parent.push_back(scope);
            if (word[i] == "{" || word[i] == "(" || word[i] == "[" || word[i] == "[@" || word[i] == "[%") scope = i;
            if (word[i] == "}" || word[i] == ")" || word[i] == "]" || word[i] == "%]") {
                if (scope < 0 || (word[i] == "}" && word[scope] != "{") ||
                    (word[i] == ")" && word[scope] != "(") || (word[i] == "%]" && word[scope] != "[%") ||
                    (word[i] == "]" && word[scope] != "[" && word[scope] != "[@")) {
                    error = "unbalanced delimiters";
                    break;
                }
                if (word[scope] == "[@") {
                    auto name = csec_token_kind_at(input, scope + 1);
                    if ((name != 'K' && name != 'I') || (i != scope + 2 &&
                        (word[scope + 2] != "(" || close[scope + 2] != i - 1))) {
                        error = "invalid attribute";
                        break;
                    }
                    if (csec_native_token_is(input, i + 1, 'O', "[@")) {
                        error = "multiple attributes on a declaration";
                        break;
                    }
                    if (csec_native_token_is(input, i + 1, 'K', "import")) {
                        error = "imports cannot have attributes";
                        break;
                    }
                }
                opens[i] = scope;
                close[scope] = i;
                scope = parent[scope];
            }
        }
        if (scope >= 0 && error.empty()) error = "unbalanced delimiters";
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

    std::unordered_map<int, int> opens;
    std::unordered_map<int, std::unordered_map<std::string, int>> bindings;
    std::unordered_map<int, std::string> renames;
    std::unordered_map<std::string, bool> identifiers;
    std::vector<std::pair<int, int>> deferred;
    std::unordered_map<std::string, std::string> returns;

    std::string fresh(std::string key) {
        while (identifiers.count(key)) key += "_";
        identifiers.emplace(key, true);
        return key;
    }

    bool label(int i) const {
        int scope = parent[i];
        return scope > 0 && word[scope] == "(" && word[i + 1] == "=" &&
            (scope + 1 == i || word[i - 1] == ",") && csec_token_kind_at(input, scope - 1) == 'I';
    }

    bool write(int i) const {
        const auto& op = word[i];
        if ((op == "|" || op == "&" || op == "^" || op == "<<" || op == ">>") && word[i + 1] == "=")
            return true;
        return op == "=" || op == "<-" || op == "+=" || op == "-=" || op == "*=" ||
            op == "/=" || op == "%=" || op == "++" || op == "--" || op == "|=" ||
            op == "&=" || op == "^=" || op == ">>=" || op == "<<=";
    }

    int lookup(int i) const {
        for (int s = parent[i]; s >= 0; s = parent[s]) {
            auto table = bindings.find(s);
            if (table == bindings.end()) continue;
            auto b = table->second.find(word[i]);
            if (b != table->second.end() && (b->second <= i || owners.count(s))) return b->second;
        }
        return -1;
    }

    void indexBindings() {
        for (const auto& pair : owners) {
            int body = pair.first;
            int open = pair.second + 2;
            if (word[open] != "(") continue;
            for (int j = open + 1; j < close[open]; j = close[j] + 1)
                if (word[j + 1] == ":") bindings[body][word[j]] = j;
        }
        const int n = static_cast<int>(close.size());
        for (int i = 0; i < n; ++i) {
            if (word[i] == "def" && parent[i] < 0 && i + 2 < n && word[i + 2] == "(") {
                int after = close[i + 2] + 1;
                if (word[after] == ":") {
                    auto result = returns.emplace(word[i + 1], word[after + 1]);
                    if (!result.second && result.first->second != word[after + 1]) result.first->second.clear();
                }
            }
            if (word[i] == "{" && i > 0) {
                int end = i - 1;
                if (word[end] == "->") --end;
                while (end > 0 && word[end] != ")" && word[end] != "{" && word[end] != "}" &&
                       word[end] != ";" && word[end] != "=") --end;
                while (end > 0 && word[end] == ")" && opens.count(end) && opens.at(end) > 0 &&
                       (word[opens.at(end) - 1] == ":" || word[opens.at(end) - 1] == "=>")) {
                    end = opens.at(end) - 2;
                }
                if (end > 0 && word[end] == ")" && opens.count(end)) {
                    int p = opens.at(end);
                    if (word[i - 1] == "->" || (p >= 2 && word[p - 2] == "def")) {
                        for (int j = p + 1; j < end; j = close[j] + 1) {
                            if (word[j + 1] == ":") bindings[i][word[j]] = j;
                        }
                    }
                }
            }
            if ((word[i] == "val" || word[i] == "var") && i + 1 < n && parent[i] >= 0 &&
                word[parent[i]] == "{") {
                if (!owners.count(parent[i]) && lookup(i + 1) >= 0)
                    renames[i + 1] = fresh("__local_" + std::to_string(i));
                bindings[parent[i]][word[i + 1]] = i + 1;
            }
        }
    }

    void validateCaptures() {
        for (const auto& pair : types) {
            const auto& t = pair.second;
            if (parent[t.start] < 0) continue;
            for (int j = t.body + 1; j < t.end; ++j) {
                if (types.count(j)) { j = types.at(j).end; continue; }
                if (csec_token_kind_at(input, j) != 'I' || word[j - 1] == "." ||
                    word[j - 1] == "def" || word[j - 1] == ":" || word[j - 1] == "new" ||
                    word[j + 1] == ":" || label(j)) continue;
                int ref = lookup(j);
                if (ref >= 0 && ref < t.start) {
                    error = "cannot capture enclosing field " + word[j];
                    return;
                }
            }
        }
    }

    int expressionEnd(int i, int end) const {
        for (int j = i; j < end; j = close[j] + 1) {
            if (word[j] == ";" || word[j] == "," || word[j] == "return" || word[j] == "val" ||
                word[j] == "var" || word[j] == "while" || word[j] == "for" ||
                (j > i && (word[j] == "if" || (write(j + 1) && word[j - 1] != ".")))) return j;
        }
        return end;
    }

    int parameterCount(int open) const {
        if (close[open] == open + 1) return 0;
        int count = 1;
        for (int i = open + 1; i < close[open]; i = close[i] + 1)
            if (word[i] == ",") ++count;
        return count;
    }

    int functionParameters(int start) const {
        while (word[start] == "(") {
            if (word[close[start] + 1] == "=>") return start;
            if (parameterCount(start) != 1) break;
            ++start;
        }
        return -1;
    }

    bool incompatible(int id, int start, int end) const {
        while (start < end && word[start] == "(" && close[start] + 1 == end) { ++start; --end; }
        if (start >= end || word[id + 1] != ":") return false;
        const int params = functionParameters(id + 2);
        if (params >= 0 && word[start] == "[") {
            int arguments = close[start] + 1;
            return arguments >= end || word[arguments] != "(" || parameterCount(params) != parameterCount(arguments);
        }
        const auto& t = word[id + 2];
        char kind = csec_token_kind_at(input, start);
        std::string source;
        if (kind == 'I' && start + 1 == end) {
            int binding = lookup(start);
            if (binding < 0) return false;
            if (word[binding + 1] == ":") source = word[binding + 2];
            else if (word[binding + 1] == "=" && word[binding + 3] == ";")
                kind = csec_token_kind_at(input, binding + 2);
        } else if (kind == 'I' && start + 1 < end && word[start + 1] == "(" && close[start + 1] + 1 == end) {
            auto it = returns.find(word[start]);
            if (it != returns.end()) source = it->second;
        } else if (start + 1 != end) return false;
        if (source == "String") kind = 'S';
        else if (source == "Boolean" || source == "Bool") kind = 'B';
        else if (source == "Double" || source == "Float") kind = 'F';
        else if (source == "Int" || csec_is_i64_type_name(source) || csec_is_i16_type_name(source)) kind = 'N';
        if (t == "Int" || csec_is_i64_type_name(t) || csec_is_i16_type_name(t))
            return kind == 'S' || kind == 'B' || kind == 'F';
        if (t == "String") return kind == 'N' || kind == 'F' || kind == 'B';
        if (t == "Boolean" || t == "Bool") return kind == 'N' || kind == 'F' || kind == 'S';
        if (t == "Double" || t == "Float") return kind == 'B' || kind == 'S';
        return false;
    }

    enum State { dead = 0, empty = 1, full = 2 };
    int flow(int i, int end, int id, int state, bool repeat = false) {
        const auto& name = word[id];
        while (i < end && error.empty() && state) {
            if (word[i] == "match" && word[i + 1] == "{" && i + 1 < end) {
                const int stop = close[i + 1];
                int joined = dead;
                bool total = false;
                for (int j = i + 2; j < stop;) {
                    if (word[j] != "case") { j = close[j] + 1; continue; }
                    int arrow = next(j + 1, stop, "=>");
                    if (arrow >= stop) break;
                    if (word[j + 1] == "_" && j + 2 == arrow) total = true;
                    int guard = next(j + 1, arrow, "if");
                    if (guard < arrow) flow(guard + 1, arrow, id, state, true);
                    int tail = next(arrow + 1, stop, "case");
                    joined |= flow(arrow + 1, tail, id, state, repeat);
                    j = tail;
                }
                state = total ? joined : joined | state;
                i = stop + 1;
                continue;
            }
            if (word[i] == "if" || word[i] == "while" || word[i] == "for") {
                const bool loop = word[i] != "if";
                int yes = dead;
                for (;;) {
                    const int body = next(i + 1, end, "{");
                    if (body >= end) return state;
                    flow(i + 1, body, id, state, true);
                    yes |= flow(body + 1, close[body], id, state, loop || repeat);
                    i = close[body] + 1;
                    if (loop || i + 1 >= end || word[i] != "else" || word[i + 1] != "if") break;
                    ++i;
                }
                if (!loop && i + 1 < end && word[i] == "else" && word[i + 1] == "{") {
                    state = yes | flow(i + 2, close[i + 1], id, state, repeat);
                    i = close[i + 1] + 1;
                } else state |= yes;
                continue;
            }
            if (word[i] == "return") {
                flow(i + 1, next(i + 1, end, ";"), id, state, true);
                return dead;
            }
            if (word[i] == "break" || word[i] == "continue") return dead;
            if (word[i] == "{") {
                const bool closure = word[i - 1] == "->";
                auto out = flow(i + 1, close[i], id, state, repeat || closure);
                if (!closure) state = out;
                i = close[i] + 1;
                continue;
            }
            if (word[i] == name && word[i - 1] != "." && !label(i) && lookup(i) == id) {
                if (write(i + 1)) {
                    if (state != empty || repeat || (word[i + 1] != "=" && word[i + 1] != "<-") ||
                        word[parent[i]] != "{") {
                        error = "cannot reassign immutable binding " + name;
                        break;
                    }
                    int stop = expressionEnd(i + 2, end);
                    if (incompatible(id, i + 2, stop)) { error = "initializer type mismatch for " + name; break; }
                    flow(i + 2, stop, id, empty, true);
                    if (stop < end && word[stop] != ";") terminators[stop] = id;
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

    bool deferredLambdaEnabled() const {
        for (int i = 4; g_argv && i < g_argc; ++i) {
            if (std::strcmp(g_argv[i], "--") == 0) break;
            if (std::strcmp(g_argv[i], "--experimental-deferred-lambda") == 0) return true;
        }
        return false;
    }

    std::unordered_map<int, int> literalBodies;
    std::unordered_map<int, int> typedInitializers;
    struct ReturnedLambda {
        std::string name;
        int open, end;
    };
    std::unordered_map<int, ReturnedLambda> returnedLambdas;
    std::unordered_map<int, std::vector<int>> inlineArguments;
    std::unordered_map<int, std::string> inlineNames;
    std::unordered_map<int, std::vector<int>> boundLambdas;
    std::unordered_map<int, int> aliases;

    void indexLambda(int open) {
        const int params = close[open] + 1;
        if (word[params] != "(") return;
        const int arrow = close[params] + 1;
        if (word[arrow] != "->" || word[arrow + 1] != "{") return;
        literalBodies[open] = arrow + 1;
        const int args = parent[open];
        if (args < 2 || word[args] != "(" || csec_token_kind_at(input, args - 1) != 'I' ||
            (open != args + 1 && word[open - 1] != ",")) return;
        const int after = close[arrow + 1] + 1;
        if (after != close[args] && word[after] != ",") return;
        const int scope = parent[args];
        if (scope < 0 || word[scope] != "{") return;
        int statement = args - 1;
        if (word[statement - 1] == "return") --statement;
        else if (typedInitializers.count(statement)) statement = typedInitializers.at(statement) - 1;
        else if (statement >= 3 && word[statement - 1] == "=") {
            statement -= 2;
            if (word[statement - 1] == "val" || word[statement - 1] == "var") --statement;
        } else if (statement != scope + 1 && word[statement - 1] != ";" && word[statement - 1] != "}") return;
        inlineNames[open] = fresh("__inline_lambda_" + std::to_string(open));
        inlineArguments[statement].push_back(open);
    }

    void checkEscapingLambda(int open, std::unordered_map<int, bool>& visited) {
        if (visited[open]) return;
        visited[open] = true;
        const int body = literalBodies.at(open);
        for (int i = open + 1; i < close[open]; ++i) {
            if (word[i] == "&") {
                error = "a lambda that captures by reference cannot escape";
                return;
            }
        }
        for (int i = body + 1; i < close[body] && error.empty(); ++i) {
            if (csec_token_kind_at(input, i) != 'I' || word[i - 1] == "." || label(i)) continue;
            int ref = lookup(i);
            while (aliases.count(ref)) ref = aliases.at(ref);
            if (ref < 0 || ref >= open) continue;
            auto found = boundLambdas.find(ref);
            if (found != boundLambdas.end()) {
                for (int capture : found->second) checkEscapingLambda(capture, visited);
                continue;
            }
            int value = ref + 1;
            if (word[value] == ":") {
                if (names.count(word[value + 1]) || word[value + 1] == "Array" || word[value + 1] == "Vector") {
                    error = "cannot capture a stack object in a returned lambda: " + word[ref];
                    return;
                }
                value += 2;
            }
            if (word[value] == "=" && (word[value + 1] == "new" ||
                (word[value + 1] == "[" && !literalBodies.count(value + 1)))) {
                error = "cannot capture a stack object in a returned lambda: " + word[ref];
                return;
            }
        }
    }

    void prepareLambdas() {
        const int n = static_cast<int>(close.size());
        std::unordered_map<int, bool> visited;
        for (int i = 1; i + 1 < n && error.empty(); ++i) {
            const bool returning = word[i] == "return";
            if (!returning && word[i] != "=") continue;
            int value = i + 1;
            const int end = close[value] + 1;
            if (word[value] == "(" && (word[end] == ";" || word[end] == "}")) {
                while (word[value] == "(") ++value;
            }
            if (value >= n) continue;
            const bool literal = literalBodies.count(value) != 0;
            const int after = literal ? close[literalBodies.at(value)] + 1 : value + 1;
            if (value > i + 1 && after + (value - i - 1) != end) continue;
            if (!literal && (csec_token_kind_at(input, value) != 'I' ||
                (word[end] != ";" && word[end] != "}"))) continue;
            if (!returning) {
                const int id = typedInitializers.count(i + 1) ? typedInitializers.at(i + 1) : lookup(i - 1);
                if (id < 0) continue;
                if (literal) boundLambdas[id].push_back(value);
                else if (id == i - 1 || typedInitializers.count(i + 1)) {
                    const int source = lookup(value);
                    if (source >= 0 && source < id) aliases[id] = source;
                }
            } else if (literal) {
                checkEscapingLambda(value, visited);
                returnedLambdas.emplace(i, ReturnedLambda{fresh("__returned_lambda_" + std::to_string(i)),
                    value, value == i + 1 ? after : end});
            } else {
                int ref = lookup(value);
                while (aliases.count(ref)) ref = aliases.at(ref);
                if (boundLambdas.count(ref))
                    for (int open : boundLambdas.at(ref)) checkEscapingLambda(open, visited);
            }
        }
    }

    void validateConstruction(const Type& t) {
        bool field = false, initializer = false;
        for (int i = t.body + 1; i < t.end; ++i) {
            if (word[i] == "{" && i > 0 && word[i - 1] == "->") {
                i = close[i];
                continue;
            }
            if (parent[i] == t.body) {
                if (word[i] == "val" || word[i] == "var" || word[i] == "def" ||
                    word[i] == "class" || word[i] == "struct" || word[i] == ";") {
                    field = (word[i] == "val" || word[i] == "var") && word[i - 1] != "def";
                    initializer = false;
                }
                if (field && word[i] == "=") initializer = true;
            }
            if (!initializer || word[i] != "new" || i + 1 >= t.end) continue;
            std::string key = word[i + 1];
            int after = i + 2;
            while (after + 1 < t.end && word[after] == ".") {
                key += "." + word[after + 1];
                after += 2;
            }
            if (word[after] != "[" && resolve(t.path, key) == names.at(t.path)) {
                bool instantiated = false;
                for (int j = 0; j < static_cast<int>(close.size()); ++j) {
                    if (j == t.body) { j = t.end; continue; }
                    if (word[j] == "new" && (word[j + 1] == word[t.start + 1] || word[j + 1] == key)) {
                        instantiated = true;
                        break;
                    }
                }
                if (!instantiated) continue;
                error = "class '" + t.path + "' eagerly constructs its own type in a field initializer "
                        "(infinite construction); reference or nullable fields are not yet supported";
                return;
            }
        }
    }

    std::unordered_map<int, std::vector<int>> stringMatches;

    void collectStringMatch(int start) {
        if (csec_token_kind_at(input, start + 1) != 'I' || word[start + 2] != "match" ||
            word[start + 3] != "{") return;
        int end = close[start + 3];
        std::vector<int> arms;
        for (int i = start + 4; i < end;) {
            if (word[i] != "case" || word[i + 2] != "=>") return;
            int following = next(i + 3, end, "case");
            if (following <= i + 3 || word[i + 3] == "{") return;
            if (word[i + 1] == "_" && following == end && !arms.empty()) {
                arms.push_back(i);
                stringMatches.emplace(start, std::move(arms));
                return;
            }
            if (csec_token_kind_at(input, i + 1) != 'S') return;
            arms.push_back(i);
            i = following;
        }
    }

    void emitStringMatch(long long out, int start, const std::string& path) {
        const auto& arms = stringMatches.at(start);
        for (size_t j = 0; j < arms.size(); ++j) {
            bool fallback = j + 1 == arms.size();
            if (!fallback) {
                csec_token_builder_append(out, 'K', "if");
                csec_token_builder_append(out, 'O', "(");
                emit(out, start + 1, start + 2, path);
                csec_token_builder_append(out, 'O', "==");
                csec_token_builder_append(out, 'S', csec_token_text_at(input, arms[j] + 1));
                csec_token_builder_append(out, 'O', ")");
                csec_token_builder_append(out, 'O', "{");
            }
            csec_token_builder_append(out, 'K', "return");
            emit(out, arms[j] + 3, fallback ? close[start + 3] : arms[j + 1], path);
            csec_token_builder_append(out, 'O', ";");
            if (!fallback) csec_token_builder_append(out, 'O', "}");
        }
    }

    #include "selfhost_checks.inc"

    void collect() {
        if (!error.empty()) return;
        checkSource();
        if (!error.empty()) return;
        const int n = static_cast<int>(close.size());
        for (int i = 0; i < n && error.empty(); ++i) {
            if (word[i] == "return" && i + 3 < n) collectStringMatch(i);
            const int scope = parent[i];
            if (word[i] == "[") indexLambda(i);
            if (word[i] == "class" || word[i] == "struct") {
                if (scope != -1 && !owners.count(scope)) continue;
                int body = i + 2;
                while (body < n && word[body] != "{" && word[body] != ";" && word[body] != "class" &&
                       word[body] != "struct" && word[body] != "def") body = close[body] + 1;
                const bool bodyless = body < n && word[body] == ";" && scope >= 0;
                if (!bodyless && (body >= n || word[body] != "{" || close[body] == body)) continue;
                const auto path = (scope == -1 ? "" : types.at(owners.at(scope)).path + ".") + word[i + 1];
                if (scope != -1 && names.count(path)) { error = "duplicate nested type " + path; return; }
                names[path] = scope == -1 ? path : fresh("__nested_" + std::to_string(i));
                types.emplace(i, Type{i, body, close[body], path, {}});
                if (!bodyless) owners[body] = i;
            }
            if (word[i] != "val" && word[i] != "var") continue;
            if (word[i + 2] == ";") { error = "expected type or initializer"; return; }
            if (word[i + 2] != ":" || (scope >= 0 && word[scope] != "{")) continue;
            int j = i + 4;
            if (j > n) continue;
            const int params = functionParameters(i + 3);
            const bool function = params >= 0;
            if (params > i + 3) {
                j = close[i + 3] + 1;
            } else if (function) {
                j = close[i + 3] + 2;
                while (j < n && word[j] == "(" && word[close[j] + 1] == "=>") j = close[j] + 2;
                if (j >= n) { error = "missing function return type"; return; }
                j = close[j] + 1;
            }
            else if (csec_token_kind_at(input, i + 3) != 'I') continue;
            while (j < n && word[j] == ".") j += 2;
            if (j < n && word[j] == "[") j = close[j] + 1;
            if (j < n && word[j] == "=") typedInitializers[j + 1] = i + 1;
            if (j < n && word[j] != ";" && word[j] != "}" && csec_token_kind_at(input, j) != 'K' &&
                csec_token_kind_at(input, j) != 'I') continue;
            if (word[i] == "var" || scope < 0) { error = "initializer required for " + word[i + 1]; return; }
            if (function && !deferredLambdaEnabled()) {
                error = "function-typed val " + word[i + 1] + " requires an initializer at declaration (use --experimental-deferred-lambda to opt in)";
                return;
            }
            for (int wrapper = i + 3; wrapper < params; ++wrapper) {
                skip[wrapper] = wrapper + 1;
                skip[close[wrapper]] = close[wrapper] + 1;
            }
            if (owners.count(scope)) {
                types.at(owners.at(scope)).fields.push_back(i);
                skip[i] = j + (word[j] == ";");
            } else {
                if (word[j] != ";") terminators[j] = i;
                deferred.emplace_back(i + 1, j + (word[j] == ";"));
            }
        }
        if (!error.empty()) return;
        checkInterfaces();
        if (!error.empty()) return;
        bool nested = false;
        for (const auto& pair : types) {
            validateConstruction(pair.second);
            if (!error.empty()) return;
            if (parent[pair.first] >= 0) nested = true;
        }
        if (deferred.empty() && skip.empty() && !nested && literalBodies.empty()) return;
        indexBindings();
        if (!literalBodies.empty()) prepareLambdas();
        if (nested) validateCaptures();
        for (auto [id, start] : deferred) {
            flow(start, close[parent[id]], id, empty);
            if (!error.empty()) return;
        }
    }

    std::string receiverType(int receiver) const {
        int id = lookup(receiver);
        if (id < 0) return "";
        int start = id + 2;
        if (word[id + 1] == "=" && word[start] == "new") ++start;
        else if (word[id + 1] != ":") return "";
        std::string key = word[start++];
        while (start + 1 < receiver && word[start] == ".") {
            key += "." + word[start + 1];
            start += 2;
        }
        int owner = parent[receiver];
        while (owner >= 0 && !owners.count(owner)) owner = parent[owner];
        return resolve(owner < 0 ? "" : types.at(owners.at(owner)).path, key);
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
                    if (word[j - 1] != "." && (label(j) || lookup(j) != field + 1)) continue;
                    if (write(j + 1)) {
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
            if (word[i + 1] == "." && write(i + 3)) {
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
            if (found == arities.end()) continue;
            if (word[open] != "(") { error = "missing constructor arguments for " + key; return; }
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
            if (stringMatches.count(i)) {
                emitStringMatch(out, i, path);
                i = close[i + 3] + 1;
                if (i < end && word[i] == ";") ++i;
                continue;
            }
            if (inlineArguments.count(i)) {
                for (int open : inlineArguments.at(i)) {
                    csec_token_builder_append(out, 'K', "val");
                    csec_token_builder_append(out, 'I', inlineNames.at(open).c_str());
                    op("=");
                    op("[");
                    emit(out, open + 1, close[literalBodies.at(open)] + 1, path);
                    op(";");
                }
            }
            if (inlineNames.count(i)) {
                csec_token_builder_append(out, 'I', inlineNames.at(i).c_str());
                i = close[literalBodies.at(i)] + 1;
                continue;
            }
            if (returnedLambdas.count(i)) {
                const auto& result = returnedLambdas.at(i);
                csec_token_builder_append(out, 'K', "val");
                csec_token_builder_append(out, 'I', result.name.c_str());
                op("=");
                emit(out, result.open, close[literalBodies.at(result.open)] + 1, path);
                op(";");
                csec_token_builder_append(out, 'K', "return");
                csec_token_builder_append(out, 'I', result.name.c_str());
                i = result.end;
                continue;
            }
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
                if (word[t.body] == ";") {
                    emit(out, i, t.body, t.path);
                    op("{");
                    op("}");
                } else emit(out, i, t.end + 1, t.path);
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
            if (!renames.empty() && kind == 'I' && i > 0 && word[i - 1] != "." && !label(i)) {
                auto replacement = renames.find(lookup(i));
                if (replacement != renames.end()) {
                    csec_token_builder_append(out, kind, replacement->second.c_str());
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
    bool rewrite = !pass.stringMatches.empty() || !pass.returnedLambdas.empty() || !pass.inlineNames.empty() ||
        !pass.renames.empty() || !pass.skip.empty() || !pass.terminators.empty();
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
