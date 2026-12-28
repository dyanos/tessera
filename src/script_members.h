#pragma once
#include "token.h"
#include <stdexcept>
#include <vector>

namespace tess_script {
inline constexpr size_t maxHostFields = 16;

inline std::string memberName(const std::string& root, const std::string& field, bool write) {
    std::string name = write ? "tessHostSet" : "tessHostGet";
    if (field.find('.') == field.npos)
        return name + std::to_string(root.size()) + "_" + root + "_" + field;
    name += "Path" + std::to_string(root.size()) + "_" + root;
    size_t start = 0;
    for (;;) {
        auto end = field.find('.', start);
        auto part = field.substr(start, end - start);
        name += "_" + std::to_string(part.size()) + "_" + part;
        if (end == field.npos) return name;
        start = end + 1;
    }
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
            auto next = i + 1;
            auto follows = [&](const char* text) {
                return next < tokens.size() && tokens[next].type == TokenType::OPERATOR && tokens[next].value == text;
            };
            std::string field;
            for (size_t n = 0; n < maxHostFields && follows(".") && next+1 < tokens.size() &&
                 tokens[next+1].type == TokenType::IDENTIFIER; ++n) {
                if (n) field += '.';
                field += tokens[next+1].value;
                next += 2;
            }
            bool write = follows("=");
            auto name = memberName(token.value, field, write);
            bool bound = registered(name);
            while (!write && !bound) {
                auto dot = field.rfind('.');
                if (dot == field.npos) break;
                field.resize(dot);
                next -= 2;
                name = memberName(token.value, field, false);
                bound = registered(name);
            }
            if (bound) {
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
