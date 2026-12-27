// lexer.cpp
#include "lexer.h"
#include "number_literal.h"
#include "identifier_utf8.h"
#include <algorithm>
#include <cctype>

namespace {
using tess::lex::isAsciiIdentifierStart;
using tess::lex::isAsciiIdentifierContinue;

using tess::lex::isMathOperator;
using tess::lex::identifierWidth;

bool isBlank(const std::string& text) {
    for (char ch : text) {
        if (!std::isspace(static_cast<unsigned char>(ch))) return false;
    }
    return true;
}

size_t interpolationEnd(const std::string& text, size_t open);

size_t quotedEnd(const std::string& text, size_t quote) {
    size_t k = quote + 1;
    while (k < text.size() && text[k] != '"') {
        if (text[k] == '\n') return std::string::npos;
        if (text[k] == '\\') {
            k += 2;
            continue;
        }
        if (text[k] == '$' && k + 1 < text.size() && text[k + 1] == '{') {
            const size_t close = interpolationEnd(text, k + 1);
            if (close != std::string::npos) {
                k = close + 1;
                continue;
            }
        }
        ++k;
    }
    return k < text.size() ? k : std::string::npos;
}

size_t interpolationTokenEnd(const std::string& text, size_t k) {
    if (text[k] == '"') return quotedEnd(text, k);
    if (text[k] == '\'') {
        const size_t close = k + (text[k + 1] == '\\' ? 3 : 2);
        if (close < text.size() && text[close] == '\'') return close;
    }
    if (text[k] == '/' && text[k + 1] == '*') {
        const size_t close = text.find("*/", k + 2);
        if (close == std::string::npos) return close;
        return close + 1;
    }
    return k;
}

size_t interpolationEnd(const std::string& text, size_t open) {
    int depth = 0;
    for (size_t k = open; k < text.size(); ++k) {
        const char ch = text[k];
        if (ch == '\n') return std::string::npos;
        const size_t end = interpolationTokenEnd(text, k);
        if (end != k) {
            if (end == std::string::npos) return std::string::npos;
            k = end;
            continue;
        }
        if (ch == '{') ++depth;
        else if (ch == '}' && --depth == 0) return k;
    }
    return std::string::npos;
}

bool isFormatSpec(const std::string& spec) {
    if (spec.empty()) return false;
    auto isAlign = [](char ch) { return ch == '<' || ch == '>' || ch == '^'; };
    auto isDigit = [](char ch) { return ch >= '0' && ch <= '9'; };
    size_t i = 0;
    if (spec.size() >= 2 && isAlign(spec[1])) i = 2;
    else if (isAlign(spec[0])) i = 1;
    if (i < spec.size() && (spec[i] == '+' || spec[i] == ' ')) ++i;
    while (i < spec.size() && isDigit(spec[i])) ++i;
    if (i < spec.size() && spec[i] == '.') {
        const size_t digits = ++i;
        while (i < spec.size() && isDigit(spec[i])) ++i;
        if (i == digits) return false;
    }
    if (i < spec.size() && std::string("dxXobfFeEgGs%").find(spec[i]) != std::string::npos) ++i;
    return i == spec.size();
}

void splitFormatSpec(const std::string& text, std::string& expression, std::string& spec) {
    int depth = 0;
    for (size_t k = 0; k < text.size(); ++k) {
        const char ch = text[k];
        const size_t end = interpolationTokenEnd(text, k);
        if (end != k) {
            if (end == std::string::npos) return;
            k = end;
            continue;
        }
        if (ch == '(' || ch == '[' || ch == '{') ++depth;
        else if (ch == ')' || ch == ']' || ch == '}') --depth;
        else if (ch == ':' && depth == 0 && isFormatSpec(text.substr(k + 1))) {
            expression = text.substr(0, k);
            spec = text.substr(k + 1);
            return;
        }
    }
}

std::string decodeStringEscapes(const std::string& text) {
    std::string decoded;
    decoded.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 >= text.size()) {
            decoded.push_back(text[i]);
            continue;
        }

        char escaped = text[++i];
        switch (escaped) {
        case 'n': decoded.push_back('\n'); break;
        case 'r': decoded.push_back('\r'); break;
        case 't': decoded.push_back('\t'); break;
        case '\\': decoded.push_back('\\'); break;
        case '"': decoded.push_back('"'); break;
        case '0': decoded.push_back('\0'); break;
        default:
            decoded.push_back(escaped);
            break;
        }
    }
    return decoded;
}
}

Lexer::Lexer(const std::string& source)
    : source(source), position(0), line(1), column(1) {
    initializeKeywords();
    initializeOperators();
}

void Lexer::initializeKeywords() {
    std::string kws[] = {
        // Core language keywords actually used by the grammar. (Removed a block of Scala-heritage
        // words -- abstract/catch/do/final/finally/forSome/implicit/lazy/package/private/protected/
        // sealed/throw/trait/try/type/with/yield -- that were reserved but unused, so common names
        // like `type`, `do`, `final`, and `private` are now usable as identifiers.)
        "case", "class", "def", "else", "extends",
        "false", "for", "if",
        "import", "match", "new", "null", "object", "override",
        "operator", "return", "super",
        "this", "true", "val", "var",
		"while", "to", "until", "and", "or", "xor", "map", "pmap", "reduce", "preduce", "filter", "external", "inline", "constexpr",
		"template", "typename", "mut", "box", "unsafe", "unatomic", "struct",
        "async", "await", "go", "build", "break", "continue", "enum",
        // Physics-DSL entry keywords (dispatch a simulation block from statement position). The body
        // words that appear only inside these blocks -- atom/bond/at/steps/dt/temperature/grid/
        // viscosity/velocity/euler/from/step/lattice/spacing/chain/mcmc -- are NOT reserved; the DSL
        // parser matches them contextually (Parser::matchWord), so they remain ordinary identifiers.
        "molecule", "cfd", "ode", "protein"
    };
    keywords.insert(kws, kws + sizeof(kws) / sizeof(kws[0]));
}

void Lexer::initializeOperators() {
    // Canonical operator set (see docs/grammar.md). The self-host lexer keeps a matching multi-character
    // list in native_runtime/lexer_runtime.inc (csec_operator_length); keep the two in sync when adding
    // or removing an operator. Matched maximal-munch (longest operator first) in matchOperator().
    std::string ops[] = {
		"=", "==", "!=", "+", "-", "*", "/", "%", "$", "$$", "\\", "<", ">", "<=", ">=", "<<", ">>", "<<|", ">>|",
		"!", "&", "|", "^", "~", ":", ".", "..", ",", ";", "(", ")", "{", "}", "[", "]", "[@", "[%", "%]", "<-", "->",
		"++", "--", "+=", "-=", "*=", "/=", "%=", "**", "_", "=>", "<:", "<%", ">:", "#", "@", "'", "?",
		"**=", "<<=", ">>=", "&=", "|=", "^=", "??"
    };
    operators.insert(ops, ops + sizeof(ops) / sizeof(ops[0]));
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;

    while (position < source.length()) {
        if (matchComment(tokens)) continue;
        if (matchWhitespace(tokens)) continue;
        if (matchNewline(tokens)) continue;
        const int startLine = line;
        const int startColumn = column;
        if (matchPrefixedStringLiteral(tokens) || matchStringLiteral(tokens) || matchCharLiteral(tokens) ||
            matchNumberLiteral(tokens) || matchIdentifierOrKeyword(tokens)) {
            tokens.back().line = startLine;
            tokens.back().column = startColumn;
            continue;
        }
        if (matchOperator(tokens)) continue;

        tokens.push_back(Token{ TokenType::UNKNOWN, std::string(1, source[position]), line, column });
        advance();
    }

    tokens.push_back(Token{ TokenType::END_OF_FILE, "", line, column });
    return tokens;
}

void Lexer::advance(int steps) {
    for (int i = 0; i < steps && position < source.size(); ++i) {
        if (source[position] == '\n') {
            ++line;
            column = 1;
        }
        else {
            ++column;
        }
        ++position;
    }
}

char Lexer::peek(int offset) const {
    if (position + offset < source.length()) {
        return source[position + offset];
    }
    else {
        return '\0';
    }
}

bool Lexer::matchComment(std::vector<Token>& tokens) {
    if (peek() == '/' && peek(1) == '/') {
        size_t start = position;
        while (peek() != '\n' && peek() != '\0') {
            advance();
        }
        std::string comment = source.substr(start, position - start);
        tokens.push_back(Token{ TokenType::COMMENT, comment, line, column });
        return true;
    }
    else if (peek() == '/' && peek(1) == '*') {
        size_t start = position;
        const int startLine = line, startColumn = column;
        advance(2);
        while (!(peek() == '*' && peek(1) == '/')) {
            if (peek() == '\0') {
                break;
            }
            advance();
        }
        if (peek() != '*') {
            tokens.push_back(Token{TokenType::UNKNOWN, "/*", startLine, startColumn});
            return true;
        }
        advance(2);
        std::string comment = source.substr(start, position - start);
        tokens.push_back(Token{ TokenType::COMMENT, comment, line, column });
        return true;
    }
    return false;
}

bool Lexer::matchWhitespace(std::vector<Token>& tokens) {
    if (std::isspace(static_cast<unsigned char>(peek())) && peek() != '\n') {
        //size_t start = position;
        while (std::isspace(static_cast<unsigned char>(peek())) && peek() != '\n') {
            advance();
        }
        //std::string whitespace = source.substr(start, position - start);
        //tokens.push_back(Token{ TokenType::WHITESPACE, whitespace, line, column });
        return true;
    }
    return false;
}

bool Lexer::matchNewline(std::vector<Token>& tokens) {
    if (peek() == '\n') {
        while (peek() == '\n') {
            advance();
        }
        //tokens.push_back(Token{ TokenType::NEWLINE, "\n", line, column });
        //advance();
        return true;
    }
    return false;
}

bool Lexer::matchStringLiteral(std::vector<Token>& tokens) {
    if (peek() != '"') return false;
    const int startLine = line;
    const int startColumn = column;
    struct Part { bool expression; std::string text; };
    std::vector<Part> parts;
    size_t i = position + 1;
    size_t segmentStart = i;
    while (i < source.size() && source[i] != '"') {
        if (source[i] == '\\') {
            i += 2;
            continue;
        }
        if (source[i] == '$' && i + 1 < source.size() && source[i + 1] == '{') {
            const size_t close = interpolationEnd(source, i + 1);
            if (close != std::string::npos && !isBlank(source.substr(i + 2, close - i - 2))) {
                parts.push_back({ false, source.substr(segmentStart, i - segmentStart) });
                parts.push_back({ true, source.substr(i + 2, close - i - 2) });
                i = close + 1;
                segmentStart = i;
                continue;
            }
        }
        ++i;
    }
    if (i >= source.size()) {
        advance(static_cast<int>(source.size() - position));
        tokens.push_back(Token{TokenType::UNKNOWN, std::string(1, '"'), startLine, startColumn});
        return true;
    }
    const size_t literalEnd = i;
    parts.push_back({ false, source.substr(segmentStart, literalEnd - segmentStart) });
    advance(static_cast<int>(literalEnd + 1 - position));

    auto push = [&](TokenType type, const std::string& value) {
        tokens.push_back(Token{ type, value, startLine, startColumn });
    };
    if (parts.size() == 1) {
        push(TokenType::STRING_LITERAL, decodeStringEscapes(parts[0].text));
        return true;
    }
    push(TokenType::OPERATOR, "(");
    push(TokenType::STRING_LITERAL, decodeStringEscapes(parts[0].text));
    for (size_t k = 1; k < parts.size(); ++k) {
        const Part& part = parts[k];
        if (!part.expression) {
            if (part.text.empty()) continue;
            push(TokenType::OPERATOR, "+");
            push(TokenType::STRING_LITERAL, decodeStringEscapes(part.text));
            continue;
        }
        std::string expressionText = part.text;
        std::string spec;
        splitFormatSpec(part.text, expressionText, spec);
        Lexer inner(expressionText);
        std::vector<Token> innerTokens = inner.tokenize();
        innerTokens.pop_back();
        push(TokenType::OPERATOR, "+");
        if (!spec.empty()) {
            push(TokenType::IDENTIFIER, "__fmt");
            push(TokenType::OPERATOR, "(");
        }
        push(TokenType::OPERATOR, "(");
        for (Token token : innerTokens) {
            token.line = startLine;
            token.column = startColumn;
            tokens.push_back(token);
        }
        push(TokenType::OPERATOR, ")");
        if (!spec.empty()) {
            push(TokenType::OPERATOR, ",");
            push(TokenType::STRING_LITERAL, spec);
            push(TokenType::OPERATOR, ")");
        }
    }
    push(TokenType::OPERATOR, ")");
    return true;
}

bool Lexer::matchPrefixedStringLiteral(std::vector<Token>& tokens) {
    char prefix = peek();
    if ((prefix != 'r' && prefix != 'R' && prefix != 'u' && prefix != 'U') || peek(1) != '"') {
        return false;
    }

    const bool raw = prefix == 'r' || prefix == 'R';
    const int startLine = line, startColumn = column;
    size_t start = position;
    advance(2);
    while (peek() != '"' && peek() != '\0') {
        if (!raw && peek() == '\\') {
            advance(2);
        }
        else {
            advance();
        }
    }

    if (peek() != '"') {
        tokens.push_back(Token{TokenType::UNKNOWN, source.substr(start, 2), startLine, startColumn});
        return true;
    }
    advance();

    std::string literal = source.substr(start + 2, position - start - 3);
    if (!raw) {
        literal = decodeStringEscapes(literal);
    }
    tokens.push_back(Token{ raw ? TokenType::REGEX_LITERAL : TokenType::STRING_LITERAL, literal, line, column });
    return true;
}

bool Lexer::matchCharLiteral(std::vector<Token>& tokens) {
    if (peek() == '\'') {
        size_t savedPos = position;
        int savedLine = line;
        int savedCol = column;
        advance();
        if (peek() == '\\') {
            advance(2);  // ?좎떛?숈삕?좎룞?쇿뜝?숈삕?좎룞???좎룞?쇿뜝?숈삕
        }
        else {
            advance();
        }
        if (peek() == '\'') {
            advance();
            std::string charLiteral = source.substr(savedPos, position - savedPos);
            tokens.push_back(Token{ TokenType::CHAR_LITERAL, charLiteral, line, column });
            return true;
        }
        position = savedPos;
        line = savedLine;
        column = savedCol;
        // ?좎룞?쇿뜝?숈삕 ?좎룞?쇿뜝?숈삕 泥섇뜝?숈삕
    }
    return false;
}

bool Lexer::matchNumberLiteral(std::vector<Token>& tokens) {
    const auto number = tess::lex::scanNumber(source.c_str() + position);
    if (!number.length) return false;
    const size_t start = position;
    advance(static_cast<int>(number.length));
    tokens.push_back(Token{number.type, source.substr(start, number.length), line, column});
    return true;
}

bool Lexer::matchIdentifierOrKeyword(std::vector<Token>& tokens) {
    if (isMathOperator(source, position)) {
        tokens.push_back(Token{TokenType::OPERATOR, source.substr(position, 3), line, column});
        advance(3);
        return true;
    }
    unsigned char first = static_cast<unsigned char>(peek());
    bool startsWithAsciiIdentifier = isAsciiIdentifierStart(first);
    bool startsWithUtf8 = first >= 0x80;

    if (!startsWithAsciiIdentifier && !startsWithUtf8) {
        return false;
    }

    size_t start = position;
    if (startsWithAsciiIdentifier) {
        advance();
    }
    else {
        const int len = identifierWidth(source, position);
        if (!len) {
            return false;
        }
        advance(len);
    }

    while (position < source.length()) {
        unsigned char ch = static_cast<unsigned char>(peek());
        if (isAsciiIdentifierContinue(ch)) {
            advance();
            continue;
        }
        if (ch >= 0x80) {
            if (isMathOperator(source, position)) break;
            const int len = identifierWidth(source, position);
            if (!len) {
                break;
            }
            advance(len);
            continue;
        }
        break;
    }

    std::string identifier = source.substr(start, position - start);
    if (keywords.find(identifier) != keywords.end()) {
        if (identifier == "true" || identifier == "false") {
            tokens.push_back(Token{ TokenType::BOOLEAN_LITERAL, identifier, line, column });
        }
        else {
            tokens.push_back(Token{ TokenType::KEYWORD, identifier, line, column });
        }
    }
    else {
        tokens.push_back(Token{ TokenType::IDENTIFIER, identifier, line, column });
    }
    return true;
}

bool Lexer::matchOperator(std::vector<Token>& tokens) {
    // ?좎룞?쇿뜝?숈삕 ?좎룞?쇿뜝?숈삕 ?좎룞?쇿뜝?숈삕?좎룞??泥섇뜝?숈삕
    // `&&` and `||` are spellings of the `and` / `or` keywords.
    const std::string pair = source.substr(position, 2);
    if (pair == "&&" || pair == "||") {
        tokens.push_back(Token{ TokenType::KEYWORD, pair == "&&" ? "and" : "or", line, column });
        advance(2);
        return true;
    }
    std::string op = "";
    size_t maxOpLength = 3;  // ?좎뙇?먯삕 ?좎룞?쇿뜝?숈삕?좎룞???좎룞?쇿뜝?숈삕 ?좎룞?쇿뜝?숈삕
    for (size_t len = maxOpLength; len > 0; --len) {
        op = source.substr(position, len);
        if (operators.find(op) != operators.end()) {
            tokens.push_back(Token{ TokenType::OPERATOR, op, line, column });
            advance(static_cast<int>(len));
            return true;
        }
    }
    return false;
}

