#include "macro_expander.h"
#include "macro_typed.h"
#include "lexer.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

namespace macros {

Registry& registry() {
    static Registry instance = [] {
        Registry r;
        for (const char* name : {"stringify", "line", "column", "file", "concat", "compile_error", "ident_concat", "quote"}) {
            MacroDef def;
            def.name = name;
            r.macros.emplace(def.name, def);
        }
        return r;
    }();
    return instance;
}

const MacroDef* Registry::find(const std::string& name) const {
    auto it = macros.find(baseName(name));
    return it == macros.end() ? nullptr : &it->second;
}

void Registry::resetUserMacros() {
    for (auto it = macros.begin(); it != macros.end();) {
        if (!it->second.typed && it->second.rules.empty() && it->second.proc == ProcKind::None) ++it;
        else it = macros.erase(it);
    }
}

void Registry::add(MacroDef def) {
    auto it = macros.find(def.name);
    if (it != macros.end()) {
        throw MacroError("macro '" + def.name + "' is already defined at line " + std::to_string(it->second.line),
                         def.line, def.column);
    }
    std::string name = def.name;
    macros.emplace(name, std::move(def));
}

std::string baseName(const std::string& value) {
    auto pos = value.find(kMarkSeparator);
    return pos == std::string::npos ? value : value.substr(0, pos);
}

bool hasMarks(const std::string& value) {
    return value.find(kMarkSeparator) != std::string::npos;
}

std::string marksOf(const std::string& value) {
    auto pos = value.find(kMarkSeparator);
    return pos == std::string::npos ? std::string() : value.substr(pos + 1);
}

std::string withMarks(const std::string& base, const std::string& marks) {
    return marks.empty() ? base : base + kMarkSeparator + marks;
}

std::string withMark(const std::string& value, uint32_t mark) {
    std::string marks = marksOf(value);
    marks += (marks.empty() ? "" : ".") + std::to_string(mark);
    return withMarks(baseName(value), marks);
}

bool isOpenDelimiter(const Token& token) {
    if (token.type != TokenType::OPERATOR) return false;
    return token.value == "(" || token.value == "[" || token.value == "{" || token.value == "[@" || token.value == "[%";
}

std::string closingFor(const std::string& open) {
    if (open == "(") return ")";
    if (open == "{") return "}";
    if (open == "[%") return "%]";
    return "]";
}

namespace {

bool isCloseDelimiter(const Token& token) {
    return token.type == TokenType::OPERATOR &&
        (token.value == ")" || token.value == "]" || token.value == "}" || token.value == "%]");
}

bool isTok(const Token& token, const char* value) {
    return token.type == TokenType::OPERATOR && token.value == value;
}

bool isNumericLiteral(TokenType type) {
    return type == TokenType::INTEGER_LITERAL || type == TokenType::FLOAT_LITERAL ||
           type == TokenType::EXPONENTIAL_LITERAL || type == TokenType::HEX_LITERAL ||
           type == TokenType::BINARY_LITERAL || type == TokenType::OCTAL_LITERAL;
}

bool isMacroLiteral(const Token& t) {
    return isNumericLiteral(t.type) || t.type == TokenType::STRING_LITERAL ||
           t.type == TokenType::CHAR_LITERAL || t.type == TokenType::BOOLEAN_LITERAL ||
           t.type == TokenType::REGEX_LITERAL ||
           (t.type == TokenType::KEYWORD && (t.value == "true" || t.value == "false"));
}

bool sameToken(const Token& a, const Token& b) {
    if (a.type != b.type) return false;
    if (a.type == TokenType::IDENTIFIER) return baseName(a.value) == baseName(b.value);
    return a.value == b.value;
}

}

size_t matchingClose(const std::vector<Token>& tokens, size_t open) {
    std::vector<std::string> stack{closingFor(tokens[open].value)};
    for (size_t i = open + 1; i < tokens.size(); ++i) {
        const Token& t = tokens[i];
        if (t.type == TokenType::END_OF_FILE) break;
        if (isOpenDelimiter(t)) {
            stack.push_back(closingFor(t.value));
        }
        else if (isCloseDelimiter(t)) {
            if (t.value != stack.back()) {
                throw MacroError("mismatched '" + t.value + "', expected '" + stack.back() + "'", t.line, t.column);
            }
            stack.pop_back();
            if (stack.empty()) return i;
        }
    }
    throw MacroError("unclosed '" + tokens[open].value + "'", tokens[open].line, tokens[open].column);
}

namespace {

bool fragmentFromName(const std::string& name, FragmentKind& kind) {
    static const std::map<std::string, FragmentKind> kinds = {
        {"ident", FragmentKind::Ident}, {"expr", FragmentKind::Expr}, {"ty", FragmentKind::Ty},
        {"pat", FragmentKind::Pat}, {"stmt", FragmentKind::Stmt}, {"block", FragmentKind::Block},
        {"item", FragmentKind::Item}, {"literal", FragmentKind::Literal}, {"tt", FragmentKind::TT},
    };
    auto it = kinds.find(name);
    if (it == kinds.end()) return false;
    kind = it->second;
    return true;
}

bool isRepeatOp(const Token& t) {
    return t.type == TokenType::OPERATOR && (t.value == "*" || t.value == "+" || t.value == "?");
}

std::vector<Node> parseTree(const std::vector<Token>& tokens, size_t begin, size_t end, bool pattern);

size_t parseRepetition(const std::vector<Token>& tokens, size_t dollar, size_t end, bool pattern, Node& out) {
    size_t open = dollar + 1;
    size_t close = matchingClose(tokens, open);
    out.kind = Node::Kind::Rep;
    out.tok = tokens[dollar];
    out.children = parseTree(tokens, open + 1, close, pattern);
    size_t i = close + 1;
    if (i < end && isRepeatOp(tokens[i])) {
        out.op = tokens[i].value;
        return i + 1;
    }
    if (i + 1 < end && !isOpenDelimiter(tokens[i]) && !isCloseDelimiter(tokens[i]) && isRepeatOp(tokens[i + 1])) {
        out.hasSeparator = true;
        out.separator = tokens[i];
        out.op = tokens[i + 1].value;
        return i + 2;
    }
    const Token& at = i < end ? tokens[i] : tokens[close];
    throw MacroError("expected '*', '+' or '?' after a repetition", at.line, at.column);
}

std::vector<Node> parseTree(const std::vector<Token>& tokens, size_t begin, size_t end, bool pattern) {
    std::vector<Node> nodes;
    size_t i = begin;
    while (i < end) {
        const Token& t = tokens[i];
        if (t.type == TokenType::COMMENT) {
            ++i;
            continue;
        }
        if (isTok(t, "$$")) {
            Node node;
            node.tok = t;
            node.tok.value = "$";
            nodes.push_back(node);
            ++i;
            continue;
        }
        if (isTok(t, "$") && i + 1 < end) {
            const Token& next = tokens[i + 1];
            if (isTok(next, "(")) {
                Node node;
                i = parseRepetition(tokens, i, end, pattern, node);
                nodes.push_back(std::move(node));
                continue;
            }
            if (next.type == TokenType::IDENTIFIER || next.type == TokenType::KEYWORD) {
                Node node;
                node.kind = Node::Kind::Var;
                node.tok = t;
                node.name = next.value;
                i += 2;
                if (pattern) {
                    if (i + 1 >= end || !isTok(tokens[i], ":") ||
                        (tokens[i + 1].type != TokenType::IDENTIFIER && tokens[i + 1].type != TokenType::KEYWORD)) {
                        throw MacroError("expected '$" + node.name + ":kind' in a macro pattern", t.line, t.column);
                    }
                    if (!fragmentFromName(tokens[i + 1].value, node.fragment)) {
                        throw MacroError("unknown fragment kind '" + tokens[i + 1].value +
                                         "' (expected ident, expr, ty, pat, stmt, block, item, literal or tt)",
                                         tokens[i + 1].line, tokens[i + 1].column);
                    }
                    i += 2;
                }
                nodes.push_back(std::move(node));
                continue;
            }
        }
        if (isOpenDelimiter(t)) {
            size_t close = matchingClose(tokens, i);
            if (close >= end) throw MacroError("unclosed '" + t.value + "'", t.line, t.column);
            Node node;
            node.kind = Node::Kind::Group;
            node.tok = t;
            node.open = t.value;
            node.close = tokens[close].value;
            node.children = parseTree(tokens, i + 1, close, pattern);
            nodes.push_back(std::move(node));
            i = close + 1;
            continue;
        }
        if (isCloseDelimiter(t)) {
            throw MacroError("unexpected '" + t.value + "'", t.line, t.column);
        }
        Node node;
        node.tok = t;
        nodes.push_back(node);
        ++i;
    }
    return nodes;
}

bool followAllowed(FragmentKind kind, const Token& next) {
    const std::string& v = next.value;
    switch (kind) {
    case FragmentKind::Expr:
        return next.type == TokenType::OPERATOR && (v == "," || v == ";");
    case FragmentKind::Stmt:
        return next.type == TokenType::OPERATOR && v == ";";
    case FragmentKind::Ty:
    case FragmentKind::Pat:
        if (next.type == TokenType::OPERATOR)
            return v == "=>" || v == "," || v == "=" || v == "|" || v == ";" || v == ":" || v == ">" || v == "{" || v == "[";
        return next.type == TokenType::KEYWORD && (v == "if" || v == "in");
    default:
        return true;
    }
}

void collectVarNames(const std::vector<Node>& nodes, std::vector<std::string>& names) {
    for (const auto& n : nodes) {
        if (n.kind == Node::Kind::Var) names.push_back(n.name);
        else if (n.kind == Node::Kind::Rep || n.kind == Node::Kind::Group) collectVarNames(n.children, names);
    }
}

void validatePattern(const std::vector<Node>& nodes, std::set<std::string>& seen) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const Node& n = nodes[i];
        if (n.kind == Node::Kind::Var) {
            if (!seen.insert(n.name).second) {
                throw MacroError("duplicate metavariable '$" + n.name + "'", n.tok.line, n.tok.column);
            }
            if (i + 1 < nodes.size()) {
                const Node* next = &nodes[i + 1];
                while (next->kind == Node::Kind::Rep && !next->children.empty()) next = &next->children.front();
                bool ok = next->kind == Node::Kind::Tok || next->kind == Node::Kind::Group
                        ? followAllowed(n.fragment, next->tok)
                        : (n.fragment != FragmentKind::Expr && n.fragment != FragmentKind::Stmt &&
                           n.fragment != FragmentKind::Ty && n.fragment != FragmentKind::Pat);
                if (!ok) {
                    throw MacroError("'$" + n.name + "' may not be followed by '" + next->tok.value + "'",
                                     next->tok.line, next->tok.column);
                }
            }
        }
        else if (n.kind == Node::Kind::Rep) {
            validatePattern(n.children, seen);
            if (!n.children.empty() && n.children.back().kind == Node::Kind::Var) {
                const Node& last = n.children.back();
                const Node* first = &n.children.front();
                while (first->kind == Node::Kind::Rep && !first->children.empty()) first = &first->children.front();
                bool restricted = last.fragment == FragmentKind::Expr || last.fragment == FragmentKind::Stmt ||
                    last.fragment == FragmentKind::Ty || last.fragment == FragmentKind::Pat;
                bool firstIsToken = first->kind == Node::Kind::Tok || first->kind == Node::Kind::Group;
                if (n.hasSeparator ? !followAllowed(last.fragment, n.separator)
                                   : restricted && (!firstIsToken || !followAllowed(last.fragment, first->tok))) {
                    throw MacroError("'$" + last.name + "' at the end of a repetition needs a separator such as ','",
                                     last.tok.line, last.tok.column);
                }
            }
        }
        else if (n.kind == Node::Kind::Group) {
            validatePattern(n.children, seen);
        }
    }
}

void validateBody(const std::vector<Node>& nodes, const std::set<std::string>& bound) {
    for (const auto& n : nodes) {
        if (n.kind == Node::Kind::Var && !bound.count(n.name)) {
            throw MacroError("unknown metavariable '$" + n.name + "'", n.tok.line, n.tok.column);
        }
        if (n.kind == Node::Kind::Rep) {
            std::vector<std::string> names;
            collectVarNames(n.children, names);
            if (names.empty()) {
                throw MacroError("a repetition in a macro body must use a metavariable", n.tok.line, n.tok.column);
            }
        }
        if (n.kind == Node::Kind::Rep || n.kind == Node::Kind::Group) validateBody(n.children, bound);
    }
}

MacroDef parseDefinition(const std::vector<Token>& tokens, size_t nameIndex, size_t open, size_t close) {
    MacroDef def;
    def.name = tokens[nameIndex].value;
    def.line = tokens[nameIndex].line;
    def.column = tokens[nameIndex].column;
    size_t i = open + 1;
    while (i < close) {
        if (tokens[i].type == TokenType::COMMENT || isTok(tokens[i], ";")) {
            ++i;
            continue;
        }
        if (!isOpenDelimiter(tokens[i])) {
            throw MacroError("expected '(' to start a macro rule, found '" + tokens[i].value + "'",
                             tokens[i].line, tokens[i].column);
        }
        Rule rule;
        rule.line = tokens[i].line;
        rule.column = tokens[i].column;
        size_t patClose = matchingClose(tokens, i);
        rule.pattern = parseTree(tokens, i + 1, patClose, true);
        i = patClose + 1;
        if (i >= close || !isTok(tokens[i], "=>")) {
            const Token& at = tokens[std::min(i, close)];
            throw MacroError("expected '=>' after a macro pattern", at.line, at.column);
        }
        ++i;
        if (i >= close || !isOpenDelimiter(tokens[i])) {
            const Token& at = tokens[std::min(i, close)];
            throw MacroError("expected '{' to start a macro body", at.line, at.column);
        }
        size_t bodyClose = matchingClose(tokens, i);
        rule.body = parseTree(tokens, i + 1, bodyClose, false);
        i = bodyClose + 1;
        std::set<std::string> seen;
        validatePattern(rule.pattern, seen);
        validateBody(rule.body, seen);
        def.rules.push_back(std::move(rule));
    }
    if (def.rules.empty()) {
        throw MacroError("macro '" + def.name + "' has no rules", def.line, def.column);
    }
    return def;
}

}

const TypedDefinition* findTyped(const std::string& name) {
    const MacroDef* def = registry().find(name);
    return def ? def->typed.get() : nullptr;
}

static size_t collectTyped(const std::vector<Token>& tokens, size_t start) {
    const Token& site = tokens[start];
    size_t i = start + 2;
    auto skip = [&] {
        while (i < tokens.size() && tokens[i].type == TokenType::COMMENT) ++i;
    };
    auto fail = [&](const std::string& message) {
        const Token& t = i < tokens.size() ? tokens[i] : site;
        throw MacroError("typed macro: " + message, t.line, t.column);
    };
    auto identifier = [&] {
        skip();
        if (i >= tokens.size() || tokens[i].type != TokenType::IDENTIFIER) fail("expected identifier");
        return tokens[i++].value;
    };
    auto take = [&](const char* op) {
        skip();
        if (i >= tokens.size() || !isTok(tokens[i], op)) return false;
        ++i;
        return true;
    };
    MacroDef def;
    def.name = identifier();
    def.line = site.line;
    def.column = site.column;
    auto typed = std::make_shared<TypedDefinition>();
    if (!take("(")) fail("expected '('");
    if (!take(")")) {
        std::set<std::string> names;
        do {
            std::string name = identifier();
            if (!names.insert(name).second) fail("duplicate parameter '" + name + "'");
            typed->parameters.push_back(name);
        } while (take(","));
        if (!take(")")) fail("expected ')'");
    }
    if (take(":")) typed->result = identifier();
    if (!take("{")) fail("expected '{'");
    size_t close = matchingClose(tokens, i - 1);
    for (; i < close; ++i) {
        if (tokens[i].type == TokenType::UNKNOWN) fail("invalid token");
        if (tokens[i].type != TokenType::COMMENT) typed->body.push_back(tokens[i]);
    }
    if (typed->body.empty()) fail("empty definition");
    def.typed = std::move(typed);
    registry().add(std::move(def));
    return close + 1;
}

static bool typedStart(const std::vector<Token>& tokens, size_t i) {
    return i + 1 < tokens.size() && tokens[i].type == TokenType::IDENTIFIER && tokens[i].value == "typed" &&
           tokens[i + 1].type == TokenType::IDENTIFIER && tokens[i + 1].value == "macro";
}

bool registerTypedModule(const std::string& source) {
    if (source.find("typed") == std::string::npos) return false;
    auto tokens = Lexer(source).tokenize();
    bool found = false;
    bool onlyTyped = true;
    for (size_t i = 0; i < tokens.size() && tokens[i].type != TokenType::END_OF_FILE;) {
        if (typedStart(tokens, i)) {
            i = collectTyped(tokens, i);
            found = true;
        } else {
            if (tokens[i].type != TokenType::COMMENT) onlyTyped = false;
            i = isOpenDelimiter(tokens[i]) ? matchingClose(tokens, i) + 1 : i + 1;
        }
    }
    return found && onlyTyped;
}

void collectDefinitions(std::vector<Token>& tokens) {
    std::vector<Token> kept;
    kept.reserve(tokens.size());
    int depth = 0;
    size_t i = 0;
    while (i < tokens.size()) {
        const Token& t = tokens[i];
        if (depth == 0 && typedStart(tokens, i)) {
            i = collectTyped(tokens, i);
            continue;
        }
        if (depth == 0 && t.type == TokenType::IDENTIFIER && t.value == "macro" && i + 2 < tokens.size() &&
            tokens[i + 1].type == TokenType::IDENTIFIER && isTok(tokens[i + 2], "{")) {
            size_t close = matchingClose(tokens, i + 2);
            registry().add(parseDefinition(tokens, i + 1, i + 2, close));
            i = close + 1;
            continue;
        }
        if (isOpenDelimiter(t)) ++depth;
        else if (isCloseDelimiter(t) && depth > 0) --depth;
        kept.push_back(t);
        ++i;
    }
    tokens.swap(kept);
}

namespace {

struct Binding {
    bool leaf = true;
    FragmentKind fragment = FragmentKind::TT;
    std::vector<Token> tokens;
    std::vector<std::map<std::string, Binding>> reps;
};

using Bindings = std::map<std::string, Binding>;

struct MatchFailure {
    size_t position;
    std::string message;
};

class Matcher {
public:
    Matcher(const std::vector<Token>& input, const FragmentParser& parseFragment)
        : input(input), parseFragment(parseFragment) {}

    bool matchSeq(const std::vector<Node>& nodes, size_t& pos, size_t end, Bindings& b) {
        for (const auto& n : nodes) {
            if (!matchNode(n, pos, end, b)) return false;
        }
        return true;
    }

    MatchFailure failure{0, ""};

private:
    const std::vector<Token>& input;
    const FragmentParser& parseFragment;

    bool fail(size_t pos, const std::string& message) {
        if (pos >= failure.position) failure = {pos, message};
        return false;
    }

    bool matchNode(const Node& n, size_t& pos, size_t end, Bindings& b) {
        switch (n.kind) {
        case Node::Kind::Tok:
            if (pos >= end) return fail(pos, "expected '" + n.tok.value + "', found end of input");
            if (!sameToken(input[pos], n.tok)) {
                return fail(pos, "expected '" + n.tok.value + "', found '" + baseName(input[pos].value) + "'");
            }
            ++pos;
            return true;
        case Node::Kind::Group: {
            if (pos >= end || !isOpenDelimiter(input[pos]) || input[pos].value != n.open) {
                return fail(pos, "expected '" + n.open + "'");
            }
            size_t close = matchingClose(input, pos);
            size_t inner = pos + 1;
            if (!matchSeq(n.children, inner, close, b)) return false;
            if (inner != close) return fail(inner, "unexpected '" + baseName(input[inner].value) + "'");
            pos = close + 1;
            return true;
        }
        case Node::Kind::Var:
            return matchVar(n, pos, end, b);
        case Node::Kind::Rep:
            return matchRep(n, pos, end, b);
        }
        return false;
    }

    bool matchVar(const Node& n, size_t& pos, size_t end, Bindings& b) {
        if (pos >= end) return fail(pos, "expected a " + kindName(n.fragment) + " for '$" + n.name + "', found end of input");
        Binding binding;
        binding.fragment = n.fragment;
        const Token& t = input[pos];
        size_t taken = 0;
        switch (n.fragment) {
        case FragmentKind::Ident:
            if (t.type != TokenType::IDENTIFIER) return fail(pos, "expected an identifier for '$" + n.name + "'");
            taken = 1;
            break;
        case FragmentKind::Literal: {
            size_t k = pos;
            if (isTok(input[k], "-") && k + 1 < end) ++k;
            if (k == pos ? !isMacroLiteral(input[k]) : !isNumericLiteral(input[k].type)) return fail(pos, "expected a literal for '$" + n.name + "'");
            taken = k - pos + 1;
            break;
        }
        case FragmentKind::TT:
            taken = isOpenDelimiter(t) ? matchingClose(input, pos) - pos + 1 : 1;
            if (isCloseDelimiter(t)) return fail(pos, "unexpected '" + t.value + "'");
            break;
        default: {
            std::vector<Token> slice(input.begin() + static_cast<std::ptrdiff_t>(pos),
                                     input.begin() + static_cast<std::ptrdiff_t>(end));
            Token eof{TokenType::END_OF_FILE, "", t.line, t.column};
            slice.push_back(eof);
            size_t originalSize = slice.size();
            try {
                taken = parseFragment(n.fragment, slice);
            }
            catch (const std::exception&) {
                return fail(pos, "expected a " + kindName(n.fragment) + " for '$" + n.name + "'");
            }
            if (slice.size() != originalSize || taken == 0 || taken > end - pos) {
                return fail(pos, "expected a " + kindName(n.fragment) + " for '$" + n.name + "'");
            }
            break;
        }
        }
        binding.tokens.assign(input.begin() + static_cast<std::ptrdiff_t>(pos),
                              input.begin() + static_cast<std::ptrdiff_t>(pos + taken));
        pos += taken;
        b[n.name] = std::move(binding);
        return true;
    }

    bool matchRep(const Node& n, size_t& pos, size_t end, Bindings& b) {
        std::vector<Bindings> iterations;
        while (pos < end) {
            if (n.op == "?" && iterations.size() == 1) break;
            size_t attempt = pos;
            if (!iterations.empty() && n.hasSeparator) {
                if (!sameToken(input[attempt], n.separator)) break;
                ++attempt;
            }
            Bindings inner;
            size_t before = attempt;
            MatchFailure saved = failure;
            if (!matchSeq(n.children, attempt, end, inner) || attempt == before) {
                if (iterations.empty() || !n.hasSeparator) failure = saved;
                break;
            }
            iterations.push_back(std::move(inner));
            pos = attempt;
        }
        if (n.op == "+" && iterations.empty()) return fail(pos, "expected at least one repetition");
        std::vector<std::string> names;
        collectVarNames(n.children, names);
        for (const auto& name : names) {
            Binding rep;
            rep.leaf = false;
            for (auto& it : iterations) rep.reps.push_back(it);
            b[name] = std::move(rep);
        }
        return true;
    }

    static std::string kindName(FragmentKind kind) {
        switch (kind) {
        case FragmentKind::Ident: return "identifier";
        case FragmentKind::Expr: return "expression";
        case FragmentKind::Ty: return "type";
        case FragmentKind::Pat: return "pattern";
        case FragmentKind::Stmt: return "statement";
        case FragmentKind::Block: return "block";
        case FragmentKind::Item: return "item";
        case FragmentKind::Literal: return "literal";
        case FragmentKind::TT: return "token tree";
        }
        return "fragment";
    }
};

struct TranscribeContext {
    uint32_t mark;
    int expansion;
    int line;
    int column;
};

const Binding* lookup(const Bindings& b, const std::string& name, const std::vector<size_t>& path) {
    auto it = b.find(name);
    if (it == b.end()) return nullptr;
    const Binding* binding = &it->second;
    for (size_t idx : path) {
        if (binding->leaf) break;
        if (idx >= binding->reps.size()) return nullptr;
        auto inner = binding->reps[idx].find(name);
        if (inner == binding->reps[idx].end()) return nullptr;
        binding = &inner->second;
    }
    return binding;
}

Token stamp(Token t, const TranscribeContext& ctx) {
    t.line = ctx.line;
    t.column = ctx.column;
    t.expansion = ctx.expansion;
    return t;
}

void transcribe(const std::vector<Node>& nodes, const Bindings& b, std::vector<size_t>& path,
                const TranscribeContext& ctx, std::vector<Token>& out) {
    for (const auto& n : nodes) {
        switch (n.kind) {
        case Node::Kind::Tok: {
            Token t = stamp(n.tok, ctx);
            if (t.type == TokenType::IDENTIFIER) t.value = withMark(t.value, ctx.mark);
            out.push_back(t);
            break;
        }
        case Node::Kind::Group:
            out.push_back(stamp(n.tok, ctx));
            transcribe(n.children, b, path, ctx, out);
            {
                Token close = stamp(n.tok, ctx);
                close.value = n.close;
                out.push_back(close);
            }
            break;
        case Node::Kind::Var: {
            const Binding* binding = lookup(b, n.name, path);
            if (!binding || !binding->leaf) {
                throw MacroError("'$" + n.name + "' is still repeating at this depth; use it inside $( ... )*",
                                 ctx.line, ctx.column);
            }
            bool wrap = binding->fragment == FragmentKind::Expr && binding->tokens.size() > 1;
            if (wrap) out.push_back(stamp(Token{TokenType::OPERATOR, "(", 0, 0}, ctx));
            for (const Token& t : binding->tokens) {
                Token copy = t;
                if (copy.expansion == 0) copy.expansion = ctx.expansion;
                out.push_back(copy);
            }
            if (wrap) out.push_back(stamp(Token{TokenType::OPERATOR, ")", 0, 0}, ctx));
            break;
        }
        case Node::Kind::Rep: {
            std::vector<std::string> names;
            collectVarNames(n.children, names);
            long count = -1;
            for (const auto& name : names) {
                auto it = b.find(name);
                if (it == b.end()) continue;
                const Binding* binding = &it->second;
                bool found = true;
                for (size_t idx : path) {
                    if (binding->leaf) break;
                    if (idx >= binding->reps.size()) { found = false; break; }
                    binding = &binding->reps[idx].at(name);
                }
                if (!found || binding->leaf) continue;
                long c = static_cast<long>(binding->reps.size());
                if (count >= 0 && c != count) {
                    throw MacroError("metavariables in one repetition repeat a different number of times",
                                     ctx.line, ctx.column);
                }
                count = c;
            }
            if (count < 0) {
                throw MacroError("a repetition in the macro body uses no repeating metavariable", ctx.line, ctx.column);
            }
            for (long i = 0; i < count; ++i) {
                if (i > 0 && n.hasSeparator) out.push_back(stamp(n.separator, ctx));
                path.push_back(static_cast<size_t>(i));
                transcribe(n.children, b, path, ctx, out);
                path.pop_back();
            }
            break;
        }
        }
    }
}

std::string quoteString(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        default: out += c;
        }
    }
    return out + "\"";
}

std::vector<std::vector<Token>> splitTopLevel(const std::vector<Token>& input, const std::string& sep) {
    std::vector<std::vector<Token>> parts;
    std::vector<Token> current;
    size_t i = 0;
    while (i < input.size()) {
        if (isTok(input[i], sep.c_str())) {
            parts.push_back(current);
            current.clear();
            ++i;
            continue;
        }
        if (isOpenDelimiter(input[i])) {
            size_t close = matchingClose(input, i);
            current.insert(current.end(), input.begin() + static_cast<std::ptrdiff_t>(i),
                           input.begin() + static_cast<std::ptrdiff_t>(close + 1));
            i = close + 1;
            continue;
        }
        current.push_back(input[i]);
        ++i;
    }
    if (!current.empty() || !parts.empty()) parts.push_back(current);
    return parts;
}

bool expandBuiltin(const std::string& name, const std::vector<Token>& input, const Token& callSite, int expansion,
                   std::vector<Token>& out) {
    auto make = [&](TokenType type, const std::string& value) {
        Token t{type, value, callSite.line, callSite.column};
        t.expansion = expansion;
        return t;
    };
    int line = callSite.line;
    int column = callSite.column;
    for (int e = expansion; e > 0; e = registry().expansions[e].parent) {
        line = registry().expansions[e].line;
        column = registry().expansions[e].column;
    }
    if (name == "stringify") {
        out.push_back(make(TokenType::STRING_LITERAL, tokensToText(input)));
        return true;
    }
    if (name == "line" || name == "column") {
        if (!input.empty()) throw MacroError(name + "! takes no arguments", callSite.line, callSite.column);
        out.push_back(make(TokenType::INTEGER_LITERAL, std::to_string(name == "line" ? line : column)));
        return true;
    }
    if (name == "file") {
        if (!input.empty()) throw MacroError("file! takes no arguments", callSite.line, callSite.column);
        out.push_back(make(TokenType::STRING_LITERAL, registry().mainFile));
        return true;
    }
    if (name == "concat") {
        std::string text;
        for (size_t i = 0; i < input.size();) {
            const bool negative = isTok(input[i], "-");
            if (negative) {
                text += "-";
                if (++i == input.size()) throw MacroError("concat! takes literals", callSite.line, callSite.column);
            }
            const Token& t = input[i++];
            if (negative ? !isNumericLiteral(t.type) : !isMacroLiteral(t)) {
                throw MacroError("concat! takes literals, found '" + baseName(t.value) + "'", t.line, t.column);
            }
            text += t.value;
            if (i < input.size() && !isTok(input[i++], ",")) {
                throw MacroError("concat! takes literals", callSite.line, callSite.column);
            }
        }
        out.push_back(make(TokenType::STRING_LITERAL, text));
        return true;
    }
    if (name == "compile_error") {
        if (input.size() != 1 || input[0].type != TokenType::STRING_LITERAL) {
            throw MacroError("compile_error! takes one string literal", callSite.line, callSite.column);
        }
        throw MacroError(input[0].value, line, column);
    }
    if (name == "quote") {
        std::vector<Token> chunk;
        bool first = true;
        auto flush = [&] {
            if (chunk.empty()) return;
            if (!first) {
                out.push_back(make(TokenType::OPERATOR, "."));
                out.push_back(make(TokenType::IDENTIFIER, "code"));
            }
            else {
                out.push_back(make(TokenType::IDENTIFIER, "parseTokens"));
            }
            out.push_back(make(TokenType::OPERATOR, "("));
            out.push_back(make(TokenType::STRING_LITERAL, tokensToText(chunk)));
            out.push_back(make(TokenType::OPERATOR, ")"));
            first = false;
            chunk.clear();
        };
        for (size_t i = 0; i < input.size(); ++i) {
            if (isTok(input[i], "#") && i + 1 < input.size() && input[i + 1].type == TokenType::IDENTIFIER) {
                flush();
                if (first) {
                    out.push_back(make(TokenType::IDENTIFIER, "tokens"));
                    out.push_back(make(TokenType::OPERATOR, "("));
                    out.push_back(make(TokenType::OPERATOR, ")"));
                    first = false;
                }
                out.push_back(make(TokenType::OPERATOR, "."));
                out.push_back(make(TokenType::IDENTIFIER, "append"));
                out.push_back(make(TokenType::OPERATOR, "("));
                out.push_back(input[i + 1]);
                out.push_back(make(TokenType::OPERATOR, ")"));
                ++i;
                continue;
            }
            chunk.push_back(input[i]);
        }
        flush();
        if (first) {
            out.push_back(make(TokenType::IDENTIFIER, "tokens"));
            out.push_back(make(TokenType::OPERATOR, "("));
            out.push_back(make(TokenType::OPERATOR, ")"));
        }
        return true;
    }
    if (name == "ident_concat") {
        auto parts = splitTopLevel(input, ",");
        if (parts.empty()) throw MacroError("ident_concat! needs at least one part", callSite.line, callSite.column);
        std::string text;
        std::string marks;
        bool first = true;
        for (const auto& part : parts) {
            if (part.size() != 1 || part[0].type == TokenType::OPERATOR) {
                throw MacroError("ident_concat! takes identifiers and literals", callSite.line, callSite.column);
            }
            if (first) marks = marksOf(part[0].value);
            first = false;
            text += baseName(part[0].value);
        }
        out.push_back(make(TokenType::IDENTIFIER, withMarks(text, marks)));
        return true;
    }
    return false;
}

bool isBuiltinName(const std::string& name) {
    return name == "stringify" || name == "line" || name == "column" || name == "file" || name == "concat" ||
        name == "compile_error" || name == "ident_concat" || name == "quote";
}

void resolveIdentConcat(std::vector<Token>& tokens, const Token& callSite, int expansion) {
    for (size_t i = 0; i + 2 < tokens.size(); ++i) {
        if (tokens[i].type != TokenType::IDENTIFIER || baseName(tokens[i].value) != "ident_concat") continue;
        if (!isTok(tokens[i + 1], "!") || !isTok(tokens[i + 2], "(")) continue;
        size_t close = matchingClose(tokens, i + 2);
        std::vector<Token> args(tokens.begin() + static_cast<std::ptrdiff_t>(i + 3),
                                tokens.begin() + static_cast<std::ptrdiff_t>(close));
        resolveIdentConcat(args, callSite, expansion);
        std::vector<Token> out;
        expandBuiltin("ident_concat", args, callSite, expansion, out);
        tokens.erase(tokens.begin() + static_cast<std::ptrdiff_t>(i), tokens.begin() + static_cast<std::ptrdiff_t>(close + 1));
        tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(i), out.begin(), out.end());
    }
}

int pushExpansion(const std::string& name, const Token& callSite, int callExpansion) {
    auto& reg = registry();
    int depth = callExpansion > 0 ? reg.expansions[callExpansion].depth + 1 : 1;
    if (depth > reg.depthLimit) {
        throw MacroError("macro expansion of '" + name + "!' exceeded the depth limit of " +
                         std::to_string(reg.depthLimit) + " (use --macro-depth=N)", callSite.line, callSite.column);
    }
    reg.expansions.push_back(Expansion{name, callSite.line, callSite.column, callExpansion, depth});
    return static_cast<int>(reg.expansions.size() - 1);
}

}

std::vector<Token> expand(const MacroDef& def, const std::vector<Token>& rawInput, const Token& callSite,
                          int callExpansion, const FragmentParser& parseFragment) {
    std::vector<Token> input;
    for (const auto& t : rawInput) {
        if (t.type != TokenType::COMMENT) input.push_back(t);
    }
    int expansion = pushExpansion(def.name, callSite, callExpansion);
    std::vector<Token> out;
    if (def.rules.empty() && isBuiltinName(def.name)) {
        expandBuiltin(def.name, input, callSite, expansion, out);
        return out;
    }
    std::vector<std::string> failures;
    for (const auto& rule : def.rules) {
        Matcher matcher(input, parseFragment);
        Bindings bindings;
        size_t pos = 0;
        bool ok = matcher.matchSeq(rule.pattern, pos, input.size(), bindings);
        if (ok && pos == input.size()) {
            uint32_t mark = registry().nextMark++;
            std::vector<size_t> path;
            transcribe(rule.body, bindings, path, TranscribeContext{mark, expansion, callSite.line, callSite.column}, out);
            resolveIdentConcat(out, callSite, expansion);
            return out;
        }
        std::string where;
        if (ok) {
            where = "unexpected '" + baseName(input[pos].value) + "'";
        }
        else {
            where = matcher.failure.message;
        }
        failures.push_back("  rule at line " + std::to_string(rule.line) + ": " + where);
    }
    std::string message = "no rule of macro '" + def.name + "!' matches this input";
    for (const auto& f : failures) message += "\n" + f;
    throw MacroError(message, callSite.line, callSite.column);
}

std::vector<Token> expandProc(const MacroDef& def, const std::vector<Token>& args, const std::vector<Token>& item,
                              const Token& callSite, int callExpansion, const StructFields* fields) {
    int expansion = pushExpansion(def.name, callSite, callExpansion);
    auto& reg = registry();
    if (!reg.procInvoker) {
        throw MacroError("procedural macro '" + def.name + "' cannot run: no macro host loaded", callSite.line,
                         callSite.column);
    }
    uint32_t mark = reg.nextMark++;
    reg.callSiteMarks = marksOf(callSite.value);
    std::vector<Token> out;
    try {
        out = reg.procInvoker(def, args, item, mark, fields);
    }
    catch (const MacroError& e) {
        if (e.line > 0) throw;
        throw MacroError(e.what(), callSite.line, callSite.column);
    }
    resolveIdentConcat(out, callSite, expansion);
    for (auto& t : out) {
        if (t.expansion == 0) t.expansion = expansion;
        if (t.line == 0) {
            t.line = callSite.line;
            t.column = callSite.column;
        }
    }
    return out;
}

std::string expansionNote(int expansion) {
    std::string note;
    auto& reg = registry();
    while (expansion > 0 && expansion < static_cast<int>(reg.expansions.size())) {
        const auto& e = reg.expansions[expansion];
        note += "\n  note: in expansion of " + e.name + "! at line " + std::to_string(e.line) + ", column " +
            std::to_string(e.column);
        expansion = e.parent;
    }
    return note;
}

static std::string tokenSpelling(const Token& token) {
    if (token.type == TokenType::STRING_LITERAL) return quoteString(token.value);
    if (token.type == TokenType::REGEX_LITERAL) return "r\"" + token.value + "\"";
    if (token.type == TokenType::IDENTIFIER) return baseName(token.value);
    return token.value;
}

std::string tokensToText(const std::vector<Token>& tokens) {
    std::string text;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const Token& t = tokens[i];
        if (t.type == TokenType::COMMENT) continue;
        std::string piece = tokenSpelling(t);
        bool glue = !text.empty() && (piece == "," || piece == ";" || piece == ")" || piece == "]" || piece == "." ||
                                      text.back() == '(' || text.back() == '[' || text.back() == '.');
        if (!text.empty() && !glue) text += ' ';
        text += piece;
    }
    return text;
}

}

namespace macros {

std::string formatExpanded(const std::vector<Token>& tokens) {
    std::string out;
    int indent = 0;
    bool lineStart = true;
    auto newline = [&] {
        if (!lineStart) out += '\n';
        lineStart = true;
    };
    for (size_t i = 0; i < tokens.size(); ++i) {
        const Token& t = tokens[i];
        if (t.type == TokenType::COMMENT || t.type == TokenType::END_OF_FILE) continue;
        std::string piece = tokenSpelling(t);
        if (t.type == TokenType::IDENTIFIER && hasMarks(t.value)) {
            std::string marks = marksOf(t.value);
            std::replace(marks.begin(), marks.end(), '.', '\'');
            piece += "'" + marks;
        }
        if (piece == ";" && lineStart) continue;
        if (piece == "}") {
            --indent;
            newline();
        }
        if (lineStart) {
            out += std::string(static_cast<size_t>(std::max(indent, 0)) * 4, ' ');
        }
        else {
            char last = out.back();
            bool attachLeft = piece == "," || piece == ";" || piece == ")" || piece == "]" || piece == "." || piece == ":" ||
                piece == "!" && i > 0 && tokens[i - 1].type == TokenType::IDENTIFIER ||
                (piece == "(" || piece == "[") && (std::isalnum(static_cast<unsigned char>(last)) || last == '_' ||
                                                   last == '\'' || last == ')' || last == ']' || last == '!');
            bool attachRight = last == '(' || last == '[' || last == '.';
            if (!attachLeft && !attachRight) out += ' ';
        }
        out += piece;
        lineStart = false;
        if (piece == "{") {
            ++indent;
            newline();
        }
        else if (piece == ";" || piece == "}") {
            newline();
        }
    }
    newline();
    return out;
}

}
