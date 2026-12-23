static bool csec_specialize_operator_templates(const char* tokens, std::string& output) {
    struct Declaration {
        int first, end;
        std::string parameter, record;
        bool isRecord;
    };
    auto kind = [&](int i) { return csec_token_kind_at(tokens, i); };
    auto text = [&](int i) { return std::string(csec_token_text_at(tokens, i)); };
    auto op = [&](int i, const char* s) { return csec_native_token_is(tokens, i, 'O', s); };
    auto kw = [&](int i, const char* s) { return csec_native_token_is(tokens, i, 'K', s); };
    auto fail = [](const char* message) {
        std::fprintf(stderr, "template: %s\n", message);
        return false;
    };
    std::unordered_map<int, Declaration> declarations;
    std::unordered_map<std::string, std::vector<std::string>> instances;
    for (int i = 0; kind(i) != 'E'; ++i) {
        if (!kw(i, "template") || !op(i+1, "<") || !kw(i+2, "typename") ||
            kind(i+3) != 'I' || !op(i+4, ">")) continue;
        int start = i+5;
        bool record = kw(start, "class") || kw(start, "struct");
        if (!record && !(kw(start, "def") && kw(start+1, "operator"))) continue;
        if (record && kind(start+1) != 'I') return fail("expected record name");
        int body = start+2;
        while (kind(body) != 'E' && !op(body, "{") && (record || !op(body, "="))) ++body;
        if (kind(body) == 'E') return fail("missing declaration body");
        int end = body+1;
        if (op(body, "{")) {
            int depth = 1;
            while (depth && kind(end) != 'E') {
                if (op(end, "{")) ++depth;
                if (op(end, "}")) --depth;
                ++end;
            }
            if (depth) return fail("unterminated declaration");
        } else {
            while (kind(end) != 'E' && !op(end, ";") && !kw(end, "def") && !kw(end, "template") &&
                   !kw(end, "class") && !kw(end, "struct")) ++end;
            if (op(end, ";")) ++end;
        }
        Declaration decl{start, end, text(i+3), {}, record};
        if (record) {
            decl.record = text(start+1);
            if (!instances.emplace(decl.record, std::vector<std::string>{}).second)
                return fail("duplicate record template");
        } else {
            for (int j = start+2; j+3 < body; ++j) {
                if (kind(j) == 'I' && op(j+1, "<") && text(j+2) == decl.parameter && op(j+3, ">")) {
                    decl.record = text(j);
                    break;
                }
            }
            if (decl.record.empty()) return fail("operator needs a generic record operand");
        }
        declarations.emplace(i, decl);
        i = end-1;
    }
    if (declarations.empty()) return true;
    auto reference = [&](int i) {
        return kind(i) == 'I' && instances.count(text(i)) && op(i+1, "<") &&
               kind(i+2) == 'I' && op(i+3, ">");
    };
    for (int i = 0; kind(i) != 'E'; ++i) {
        if (declarations.count(i)) {
            i = declarations.at(i).end-1;
            continue;
        }
        if (!reference(i)) continue;
        auto& args = instances.at(text(i));
        auto arg = text(i+2);
        if (std::find(args.begin(), args.end(), arg) == args.end()) args.push_back(arg);
    }
    auto emit = [&](int& i, const Declaration* decl, const std::string& arg) {
        auto value = text(i);
        if (reference(i) || (decl && decl->isRecord && i == decl->first+1)) {
            auto actual = arg;
            if (reference(i)) {
                actual = text(i+2);
                if (decl && actual == decl->parameter) actual = arg;
                i += 3;
            }
            output += "I:__tess_spec_" + std::to_string(value.size()) + "_" + value + "_" + actual + "\n";
        } else {
            if (decl && kind(i) == 'I' && value == decl->parameter) value = arg;
            output += std::string(1, kind(i)) + ":" + value + "\n";
        }
    };
    for (int i = 0; kind(i) != 'E'; ++i) {
        auto it = declarations.find(i);
        if (it == declarations.end()) {
            emit(i, nullptr, {});
            continue;
        }
        const auto& decl = it->second;
        if (!instances.count(decl.record)) return fail("unknown record template");
        for (const auto& arg : instances.at(decl.record)) {
            if (!decl.isRecord) output += "K:template\n";
            for (int j = decl.first; j < decl.end; ++j) emit(j, &decl, arg);
        }
        i = decl.end-1;
    }
    output += "E:<eof>\n";
    return true;
}
