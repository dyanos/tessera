#pragma once
#include "token.h"
#include <stdexcept>
#include <vector>

namespace tess_script {
inline std::string memberName(const std::string& root, const std::string& field, bool write) {
    return std::string(write ? "tessHostSet" : "tessHostGet") + std::to_string(root.size()) + "_" + root + "_" + field;
}

template<class Registered>
void lowerMembers(std::vector<Token>& tokens, Registered registered) {
    std::vector<Token> out;
    bool setter = false;
    int depth = 0;
    auto op = [&](const char* text, const Token& at) {
        out.push_back({TokenType::OPERATOR, text, at.line, at.column});
    };
    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        bool punct = token.type == TokenType::OPERATOR;
        if (setter && (token.type == TokenType::END_OF_FILE ||
            (!depth && ((punct && (token.value == ";" || token.value == "}")) ||
                        token.line != out.back().line)))) {
            op(")", out.back());
            setter = false;
        }
        if (setter && punct) {
            if (token.value == "(") ++depth;
            if (token.value == ")") --depth;
        }
        if (token.type == TokenType::IDENTIFIER && (out.empty() || out.back().type != TokenType::OPERATOR || out.back().value != ".")) {
            bool member = i + 2 < tokens.size() && tokens[i+1].type == TokenType::OPERATOR &&
                          tokens[i+1].value == "." && tokens[i+2].type == TokenType::IDENTIFIER;
            auto next = i + (member ? 3 : 1);
            auto follows = [&](const char* text) {
                return next < tokens.size() && tokens[next].type == TokenType::OPERATOR && tokens[next].value == text;
            };
            bool write = follows("=");
            auto name = memberName(token.value, member ? tokens[i+2].value : "", write);
            if (registered(name)) {
                out.push_back({TokenType::IDENTIFIER, name, token.line, token.column});
                if (write) {
                    if (setter) throw std::runtime_error("Nested host assignment");
                    setter = true;
                    depth = 0;
                    op("(", token);
                    i = next;
                } else {
                    if (!follows("(")) {
                        op("(", token);
                        op(")", token);
                    }
                    i = next - 1;
                }
                continue;
            }
        }
        out.push_back(std::move(tokens[i]));
    }
    tokens.swap(out);
}
}
