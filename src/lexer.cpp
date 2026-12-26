// lexer.cpp
#include "lexer.h"
#include <algorithm>
#include <cctype>

namespace {
bool isAsciiIdentifierStart(unsigned char ch) {
    return (ch == '_') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

bool isAsciiIdentifierContinue(unsigned char ch) {
    return isAsciiIdentifierStart(ch) || (ch >= '0' && ch <= '9');
}

int utf8SequenceLength(unsigned char lead) {
    if ((lead & 0x80) == 0x00) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 0;
}

bool isUtf8Continuation(unsigned char ch) {
    return (ch & 0xC0) == 0x80;
}

bool consumeUtf8CodePoint(const std::string& text, size_t pos, int* outLen) {
    if (pos >= text.size()) {
        return false;
    }

    unsigned char lead = static_cast<unsigned char>(text[pos]);
    int len = utf8SequenceLength(lead);
    if (len <= 1) {
        return false;
    }
    if (pos + static_cast<size_t>(len) > text.size()) {
        return false;
    }
    for (int i = 1; i < len; ++i) {
        unsigned char cont = static_cast<unsigned char>(text[pos + i]);
        if (!isUtf8Continuation(cont)) {
            return false;
        }
    }
    *outLen = len;
    return true;
}

bool isMathOperator(const std::string& text, size_t pos) {
    if (pos + 3 > text.size() || static_cast<unsigned char>(text[pos]) != 0xe2) return false;
    const unsigned char middle = text[pos + 1];
    return ((middle >= 0x88 && middle <= 0x8b) || (middle >= 0xa8 && middle <= 0xab))
        && isUtf8Continuation(text[pos + 2]);
}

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

size_t interpolationEnd(const std::string& text, size_t open) {
    int depth = 0;
    for (size_t k = open; k < text.size(); ++k) {
        const char ch = text[k];
        if (ch == '\n') return std::string::npos;
        if (ch == '"') {
            k = quotedEnd(text, k);
            if (k == std::string::npos) return std::string::npos;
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
        if (ch == '"') {
            const size_t end = quotedEnd(text, k);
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
        if (!innerTokens.empty() && innerTokens.back().type == TokenType::END_OF_FILE) innerTokens.pop_back();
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
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    if (!digit(peek())) return false;

    const size_t start = position;
    auto emit = [&](TokenType type) {
        tokens.push_back(Token{type, source.substr(start, position - start), line, column});
        return true;
    };

    if (peek() == '0') {
        const char prefix = peek(1);
        const bool hex = prefix == 'x' || prefix == 'X';
        const bool bin = prefix == 'b' || prefix == 'B';
        const bool oct = prefix == 'o' || prefix == 'O';
        if (hex || bin || oct) {
            advance(2);
            const size_t firstDigit = position;
            const char lastDigit = bin ? '1' : '7';
            while (hex ? std::isxdigit(static_cast<unsigned char>(peek())) :
                   (digit(peek()) && peek() <= lastDigit)) {
                advance();
            }
            if (position == firstDigit || isAsciiIdentifierContinue(peek())) {
                while (isAsciiIdentifierContinue(peek())) advance();
                return emit(TokenType::UNKNOWN);
            }
            return emit(hex ? TokenType::HEX_LITERAL : bin ? TokenType::BINARY_LITERAL : TokenType::OCTAL_LITERAL);
        }
    }

    while (digit(peek())) advance();
    bool decimal = false;
    if (peek() == '.' && peek(1) != '.') {
        const auto next = static_cast<unsigned char>(peek(1));
        const bool floatSuffix = (next == 'f' || next == 'F') && !isAsciiIdentifierContinue(peek(2)) && peek(2) != '(';
        const bool exponent = (next == 'e' || next == 'E') && (digit(peek(2)) || peek(2) == '+' || peek(2) == '-');
        if ((isAsciiIdentifierStart(next) || next >= 0x80) && !floatSuffix && !exponent) {
            return emit(TokenType::INTEGER_LITERAL);
        }
        decimal = true;
        advance();
        while (digit(peek())) advance();
    }
    if (peek() == 'e' || peek() == 'E') {
        advance();
        if (peek() == '+' || peek() == '-') advance();
        if (!digit(peek())) return emit(TokenType::UNKNOWN);
        while (digit(peek())) advance();
        decimal = true;
    }
    if (!decimal) return emit(TokenType::INTEGER_LITERAL);
    if (peek() == 'f' || peek() == 'F') {
        advance();
        return emit(TokenType::FLOAT_LITERAL);
    }
    return emit(TokenType::EXPONENTIAL_LITERAL);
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
        int len = 0;
        if (!consumeUtf8CodePoint(source, position, &len)) {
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
            int len = 0;
            if (!consumeUtf8CodePoint(source, position, &len)) {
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

