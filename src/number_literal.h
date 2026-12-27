#pragma once

#include "token.h"
#include <cctype>
#include <cstddef>

namespace tess::lex {

inline bool isAsciiIdentifierStart(unsigned char ch) {
    return (ch == '_') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline bool isAsciiIdentifierContinue(unsigned char ch) {
    return isAsciiIdentifierStart(ch) || (ch >= '0' && ch <= '9');
}

struct NumberLiteral {
    TokenType type;
    std::size_t length;
};

inline NumberLiteral scanNumber(const char* source) {
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    if (!digit(*source)) return {TokenType::UNKNOWN, 0};
    std::size_t length = 0;
    auto peek = [&](std::size_t offset = 0) { return source[length + offset]; };
    auto emit = [&](TokenType type) { return NumberLiteral{type, length}; };

    if (peek() == '0') {
        const char prefix = peek(1);
        const bool hex = prefix == 'x' || prefix == 'X';
        const bool bin = prefix == 'b' || prefix == 'B';
        const bool oct = prefix == 'o' || prefix == 'O';
        if (hex || bin || oct) {
            length += 2;
            const std::size_t firstDigit = length;
            const char lastDigit = bin ? '1' : '7';
            while (hex ? std::isxdigit(static_cast<unsigned char>(peek())) :
                   (digit(peek()) && peek() <= lastDigit)) {
                ++length;
            }
            if (length == firstDigit || isAsciiIdentifierContinue(peek())) {
                while (isAsciiIdentifierContinue(peek())) ++length;
                return emit(TokenType::UNKNOWN);
            }
            return emit(hex ? TokenType::HEX_LITERAL : bin ? TokenType::BINARY_LITERAL : TokenType::OCTAL_LITERAL);
        }
    }

    while (digit(peek())) ++length;
    bool decimal = false;
    if (peek() == '.' && peek(1) != '.') {
        const auto next = static_cast<unsigned char>(peek(1));
        const bool floatSuffix = (next == 'f' || next == 'F') && !isAsciiIdentifierContinue(peek(2)) && peek(2) != '(';
        const bool exponent = (next == 'e' || next == 'E') && (digit(peek(2)) || peek(2) == '+' || peek(2) == '-');
        if ((isAsciiIdentifierStart(next) || next >= 0x80) && !floatSuffix && !exponent) {
            return emit(TokenType::INTEGER_LITERAL);
        }
        decimal = true;
        ++length;
        while (digit(peek())) ++length;
    }
    if (peek() == 'e' || peek() == 'E') {
        ++length;
        if (peek() == '+' || peek() == '-') ++length;
        if (!digit(peek())) return emit(TokenType::UNKNOWN);
        while (digit(peek())) ++length;
        decimal = true;
    }
    if (!decimal) return emit(TokenType::INTEGER_LITERAL);
    if (peek() == 'f' || peek() == 'F') {
        ++length;
        return emit(TokenType::FLOAT_LITERAL);
    }
    return emit(TokenType::EXPONENTIAL_LITERAL);
}

}
