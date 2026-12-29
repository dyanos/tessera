struct CsecLambdaSignature {
    std::vector<std::string> parameters;
    std::string result;
};

static bool csec_lambda_identifier(const char* tokens, int i) {
    return csec_token_kind_at(tokens,i) == 'I' || csec_native_token_is(tokens,i,'K',"inner") ||
        csec_native_token_is(tokens,i,'K',"outer") || csec_native_token_is(tokens,i,'K',"tensor");
}

struct CsecLambdaScope {
    inline static thread_local CsecLambdaScope* active = nullptr;
    CsecLambdaScope* previous = active;
    bool failed = false;
    bool emittingLambda = false;
    const char* tokens = nullptr;
    std::vector<int> parent;
    std::unordered_map<int, std::unordered_map<std::string, int>> bindings;
    std::unordered_map<int, CsecLambdaSignature> signatures;
    std::unordered_map<int, bool> namedFunctions;
    std::unordered_map<int, std::string> types;
    CsecLambdaScope() { active = this; }
    ~CsecLambdaScope() { active = previous; }

    bool index(const char* input) {
        if (!input || (!std::strstr(input, "O:->") && !std::strstr(input, "O:)\nO:=>"))) return false;
        tokens = input;
        int scope = -1;
        for (int i = 0; csec_token_kind_at(tokens, i) != 'E'; ++i) {
            parent.push_back(scope);
            if (csec_native_token_is(tokens, i, 'O', "{")) scope = i;
            if (csec_native_token_is(tokens, i, 'O', "}") && scope >= 0) scope = parent[scope];
            if (csec_native_token_is(tokens, i, 'K', "val") || csec_native_token_is(tokens, i, 'K', "var")) {
                bindings[scope][csec_token_text_at(tokens, i+1)] = i+1;
            }
            if (!csec_native_token_is(tokens, i, 'O', "(")) continue;
            int close = csec_find_closing_token(tokens, i, tokenCountCached(tokens), "(", ")");
            if (close < 0) continue;
            const bool lambda = csec_native_token_is(tokens, close + 1, 'O', "->");
            const int body = lambda ? close + 2 : i - 2;
            if (body < 0 || !(lambda ? csec_native_token_is(tokens, body, 'O', "{")
                                    : csec_native_token_is(tokens, body, 'K', "def"))) continue;
            for (int j = i+1; j < close; ++j) {
                if (!csec_lambda_identifier(tokens,j)) continue;
                if (csec_native_token_is(tokens,j+1,'O',":")) {
                    bindings[body][csec_token_text_at(tokens,j)] = j;
                } else if (lambda &&
                           (j == i+1 || csec_native_token_is(tokens,j-1,'O',","))) {
                    bindings[body][csec_token_text_at(tokens,j)] = j;
                    types[j] = "Int";
                }
            }
        }
        return true;
    }

    int binding(int scope, const std::string& name) const {
        const auto frame = bindings.find(scope);
        if (frame == bindings.end()) return -1;
        const auto found = frame->second.find(name);
        return found == frame->second.end() ? -1 : found->second;
    }

    int resolve(int use, const std::string& name) const {
        if (use < 0 || use >= static_cast<int>(parent.size())) return -1;
        const int function = csec_enclosing_function_decl_start(tokens, use);
        int scope = parent[use];
        for (; scope > function; scope = parent[scope]) {
            const int local = binding(scope, name);
            if (local >= 0 && local <= use) return local;
        }
        if (function >= 0) {
            const int parameter = binding(function, name);
            if (parameter >= 0) return parameter;
        }
        for (; scope >= 0; scope = parent[scope]) {
            const int outer = binding(scope, name);
            if (outer >= 0 && outer <= use) return outer;
        }
        return -1;
    }
};

static void csec_lambda_error(const std::string& message) {
    auto* state = CsecLambdaScope::active;
    if (!state || !state->failed) std::fprintf(stderr, "Type error: %s\n", message.c_str());
    if (state) state->failed = true;
}

static int csec_lambda_symbol(const char* tokens, int use, const std::string& name) {
    auto* scope = CsecLambdaScope::active;
    return scope && scope->tokens == tokens ? scope->resolve(use, name) : -1;
}

static bool csec_returns_closure(const char* tokens, int function) {
    if (function < 0) return false;
    const int close = csec_function_param_end(tokens, function);
    return close >= 0 && csec_native_token_is(tokens, close+1, 'O', ":") &&
        csec_native_token_is(tokens, close+2, 'O', "(");
}

static CsecLambdaSignature csec_lambda_signature(const char*, int, const std::string&);
static std::string csec_binding_type(const char*, int, const std::string&);

static std::string csec_lambda_value_type(const char* tokens, int first, int end) {
    while (end > first && csec_native_token_is(tokens,end-1,'O',";")) --end;
    if (first >= end) return {};
    if (csec_expression_is_boolean(tokens, first, end)) return "Boolean";
    std::string type;
    for (int i=first; i<end; ++i) {
        std::string next;
        const auto kind = csec_token_kind_at(tokens,i);
        if (csec_lambda_identifier(tokens,i)) {
            const std::string name = csec_token_text_at(tokens,i);
            if (i > first && csec_native_token_is(tokens,i-1,'O',".")) {
                if (name == "length") type = "Int";
                else {
                    const int owner = csec_find_class_declaration(tokens,type.c_str());
                    if (owner >= 0) {
                        for (const auto& field : csec_class_constructor_params(tokens,owner))
                            if (field.first == name) type = field.second;
                    }
                }
                continue;
            }
            if (csec_native_token_is(tokens,i+1,'O',"(")) {
                next = csec_lambda_signature(tokens,i,name).result;
                int fn = csec_top_level_function_declaration(tokens,name.c_str());
                if (next.empty() && fn>=0) next = csec_token_text_at(tokens,csec_function_param_end(tokens,fn)+2);
                int close = csec_find_closing_token(tokens,i+1,end,"(",")");
                if (close>i) i=close;
            } else next = csec_binding_type(tokens,i,name);
        } else if (kind == 'S') next = "String";
        else if (kind == 'C') next = "Char";
        else if (kind == 'B') next = "Boolean";
        else if (kind == 'F') {
            std::string text = csec_token_text_at(tokens,i);
            next = !text.empty() && text.back() == 'f' ? "Float" : "Double";
        } else if (kind == 'N') next = "Int";
        if (next.empty()) continue;
        if (type.empty() || next == "String" || (type != "String" && next == "Double") ||
            (type == "Int" && (next == "Long" || next == "Float"))) type = next;
    }
    return type;
}

static std::string csec_binding_type(const char* tokens, int use, const std::string& name) {
    int id = csec_lambda_symbol(tokens,use,name);
    if (id < 0) return {};
    auto& types = CsecLambdaScope::active->types;
    if (types.count(id)) return types.at(id);
    types[id] = "";
    std::string type;
    if (csec_native_token_is(tokens,id+1,'O',":")) type = csec_token_text_at(tokens,id+2);
    else if (csec_native_token_is(tokens,id+1,'O',"=")) {
        const int end = csec_advance_statement(tokens,id-1,tokenCountCached(tokens));
        if (csec_lambda_declaration(tokens,id-1,end)) type = "(";
        else if (csec_native_token_is(tokens,id+2,'K',"new")) type = csec_token_text_at(tokens,id+3);
        else type = csec_c_local_type(tokens,id-1,end,id+1);
        if (type.empty() || type == "unknown" || type == "Int") {
            auto inferred = csec_lambda_value_type(tokens,id+2,end);
            if (!inferred.empty()) type = inferred;
        }
    }
    return types[id] = type;
}

static CsecLambdaSignature csec_read_signature(const char* tokens, int open, bool named) {
    CsecLambdaSignature sig;
    int close = csec_find_closing_token(tokens,open,tokenCountCached(tokens),"(",")");
    if (close < 0) return {};
    for (int j=open+1; j<close;) {
        int type = named ? (csec_native_token_is(tokens,j+1,'O',":") ? j+2 : close) : j;
        sig.parameters.emplace_back(type < close ? csec_token_text_at(tokens,type) : "Int");
        while (j<close && !csec_is_argument_separator(tokens,close,j)) ++j;
        ++j;
    }
    if (!named && csec_native_token_is(tokens,close+1,'O',"=>")) sig.result = csec_token_text_at(tokens,close+2);
    return sig;
}

static bool csec_lambda_compatible(const std::string& expected, const std::string& actual) {
    if (expected.empty() || actual.empty() || actual == "unknown" || expected == actual) return true;
    if (expected.front() == '(' && actual.front() == '(') return true;
    return std::strcmp(csec_llvm_type_for_name(expected), "ptr") != 0 &&
        std::strcmp(csec_llvm_type_for_name(actual), "ptr") != 0;
}

static CsecLambdaSignature csec_lambda_shape(const char* tokens, int decl, int end) {
    int first=-1,last=-1;
    if (!csec_lambda_declaration(tokens,decl,end,&first,&last)) return {};
    int open = csec_find_top_level_operator(tokens,decl,end,1)+1;
    auto sig = csec_read_signature(tokens,csec_find_closing_token(tokens,open,end,"[","]")+1,true);
    int id = csec_native_token_is(tokens,decl,'K',"val") || csec_native_token_is(tokens,decl,'K',"var")
        ? decl+1 : csec_lambda_symbol(tokens,decl,csec_token_text_at(tokens,decl));
    if (id >= 0 && csec_native_token_is(tokens,id+1,'O',":")) {
        auto expected = csec_read_signature(tokens,id+2,false);
        if (sig.parameters != expected.parameters) csec_lambda_error("lambda parameter types do not match declaration");
        sig.result = expected.result;
    }
    for (int i=first; i<last; ++i) {
        if (csec_native_token_is(tokens,i,'O',"->") && csec_native_token_is(tokens,i+1,'O',"{")) {
            int skip = csec_find_closing_token(tokens,i+1,last,"{","}");
            if (skip>i) i=skip;
        } else if (csec_native_token_is(tokens,i,'K',"return")) {
            const auto actual = csec_lambda_value_type(tokens,i+1,csec_advance_statement(tokens,i,last));
            if (sig.result.empty()) sig.result = actual;
            else if (!csec_lambda_compatible(sig.result, actual)) csec_lambda_error("incompatible lambda return type");
        }
    }
    if (sig.result.empty()) csec_lambda_error("cannot determine lambda return type");
    return sig;
}

static CsecLambdaSignature csec_lambda_signature(const char* tokens, int use, const std::string& name) {
    int id = csec_lambda_symbol(tokens,use,name);
    if (id<0) return {};
    auto& cache = CsecLambdaScope::active->signatures;
    if (cache.count(id)) return cache.at(id);
    cache[id] = {};
    if (csec_native_token_is(tokens,id+1,'O',":") && csec_native_token_is(tokens,id+2,'O',"("))
        return cache[id] = csec_read_signature(tokens,id+2,false);
    if (!csec_native_token_is(tokens,id+1,'O',"=")) return {};
    if (csec_native_token_is(tokens,id+2,'O',"["))
        return cache[id] = csec_lambda_shape(tokens,id-1,csec_advance_statement(tokens,id-1,tokenCountCached(tokens)));
    if (csec_lambda_identifier(tokens,id+2) && csec_native_token_is(tokens,id+3,'O',";"))
        return cache[id] = csec_lambda_signature(tokens,id+2,csec_token_text_at(tokens,id+2));
    if (csec_lambda_identifier(tokens,id+2) && csec_native_token_is(tokens,id+3,'O',"(")) {
        int fn = csec_top_level_function_declaration(tokens,csec_token_text_at(tokens,id+2));
        if (csec_returns_closure(tokens,fn)) return cache[id] = csec_read_signature(tokens,csec_function_param_end(tokens,fn)+2,false);
    }
    return {};
}
