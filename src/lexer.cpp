// lexer.cpp
#include "lexer.h"
#include "number_literal.h"
#include "identifier_utf8.h"
#include "interpolation.h"
#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>

namespace {
using tess::lex::isAsciiIdentifierStart;
using tess::lex::isAsciiIdentifierContinue;

using tess::lex::isMathOperator;
using tess::lex::identifierWidth;

bool isBlank(std::string_view text) {
    for (char ch : text) {
        if (!std::isspace(static_cast<unsigned char>(ch))) return false;
    }
    return true;
}

void appendEscape(const std::string& text, size_t& cursor, std::string& decoded) {
    if (++cursor == text.size()) return;
    const char escaped = text[cursor++];
    switch (escaped) {
    case 'n': decoded.push_back('\n'); break;
    case 'r': decoded.push_back('\r'); break;
    case 't': decoded.push_back('\t'); break;
    case '\\': decoded.push_back('\\'); break;
    case '"': decoded.push_back('"'); break;
    case '0': decoded.push_back('\0'); break;
    default: decoded.push_back(escaped); break;
    }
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
    struct Part { bool expression; std::string text; std::string spec{}; size_t offset{}; };
    std::vector<Part> parts;
    size_t i = position + 1;
    std::string segment;
    while (i < source.size() && source[i] != '"') {
        if (source[i] == '\\') {
            appendEscape(source, i, segment);
            continue;
        }
        if (source[i] == '$' && i + 1 < source.size() && source[i + 1] == '{') {
            const auto [close, separator] = tess::lex::interpolationEnd(source, i + 1);
            if (close != std::string::npos && !isBlank(std::string_view(source).substr(i + 2, close - i - 2))) {
                parts.push_back({ false, std::move(segment) });
                const auto end = std::min(close, separator);
                parts.push_back({ true, source.substr(i + 2, end - i - 2),
                    end == close ? std::string{} : source.substr(end + 1, close - end - 1), i + 2 });
                i = close + 1;
                segment.clear();
                continue;
            }
        }
        segment.push_back(source[i++]);
    }
    if (i >= source.size()) {
        advance(static_cast<int>(source.size() - position));
        tokens.push_back(Token{TokenType::UNKNOWN, std::string(1, '"'), startLine, startColumn});
        return true;
    }
    const size_t literalEnd = i;
    parts.push_back({ false, std::move(segment) });

    auto push = [&](TokenType type, const std::string& value) {
        tokens.push_back(Token{ type, value, startLine, startColumn });
    };
    if (parts.size() == 1) {
        advance(static_cast<int>(literalEnd + 1 - position));
        push(TokenType::STRING_LITERAL, parts[0].text);
        return true;
    }
    push(TokenType::OPERATOR, "(");
    push(TokenType::STRING_LITERAL, parts[0].text);
    for (size_t k = 1; k < parts.size(); ++k) {
        const Part& part = parts[k];
        if (!part.expression) {
            if (part.text.empty()) continue;
            push(TokenType::OPERATOR, "+");
            push(TokenType::STRING_LITERAL, part.text);
            continue;
        }
        const auto& spec = part.spec;
        advance(static_cast<int>(part.offset - position));
        Lexer inner(part.text);
        inner.line = line;
        inner.column = column;
        std::vector<Token> innerTokens = inner.tokenize();
        innerTokens.pop_back();
        push(TokenType::OPERATOR, "+");
        if (!spec.empty()) {
            push(TokenType::IDENTIFIER, "__fmt");
            push(TokenType::OPERATOR, "(");
        }
        push(TokenType::OPERATOR, "(");
        for (auto& token : innerTokens) tokens.push_back(std::move(token));
        push(TokenType::OPERATOR, ")");
        if (!spec.empty()) {
            push(TokenType::OPERATOR, ",");
            push(TokenType::STRING_LITERAL, spec);
            push(TokenType::OPERATOR, ")");
        }
    }
    advance(static_cast<int>(literalEnd + 1 - position));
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
    std::string literal;
    size_t cursor = start + 2;
    while (source[cursor] != '"' && source[cursor] != '\0') {
        if (!raw && source[cursor] == '\\') {
            appendEscape(source, cursor, literal);
        }
        else {
            literal.push_back(source[cursor++]);
        }
    }
    advance(static_cast<int>(cursor - start));
    if (peek() != '"') {
        tokens.push_back(Token{TokenType::UNKNOWN, source.substr(start, 2), startLine, startColumn});
        return true;
    }
    advance();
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

