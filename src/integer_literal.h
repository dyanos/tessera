#pragma once

#include "token.h"
#include <string>

struct IntegerLiteral {
    const char* digits;
    int base;

    IntegerLiteral(TokenType kind, const std::string& text) : digits(text.c_str()), base(10) {
        switch (kind) {
        case TokenType::HEX_LITERAL: base = 16; break;
        case TokenType::BINARY_LITERAL: base = 2; break;
        case TokenType::OCTAL_LITERAL: base = 8; break;
        default:
            if (text.find_first_of("89") == std::string::npos) base = 0;
            return;
        }
        digits += 2;
    }
};
