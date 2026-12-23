#pragma once

#include "ctfe.h"
#include "parser.h"
#include "macro_typed.h"
#include "tensor_shape.h"
#include <algorithm>

namespace typed {
enum class Dependency { None, Direct, Computed };

inline Dependency resultDependency(const macros::TypedDefinition& definition, const std::string& parameter) {
    if (!definition.result.empty()) return Dependency::None;
    const auto& tokens = definition.body;
    bool used = false;
    bool direct = true;
    bool emitted = false;
    bool inRequirement = false;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        if (token.type == TokenType::STRING_LITERAL) continue;
        if (token.value == "require") inRequirement = true;
        if (token.value == ";") inRequirement = false;
        if (inRequirement) continue;
        if (token.value == "yield") {
            emitted = true;
            if (i + 2 >= tokens.size() || tokens[i + 1].type != TokenType::IDENTIFIER ||
                tokens[i + 1].value != parameter || tokens[i + 2].value != ";") direct = false;
        }
        if (token.type == TokenType::IDENTIFIER && token.value == parameter) used = true;
    }
    if (!used || !emitted) return Dependency::None;
    return direct ? Dependency::Direct : Dependency::Computed;
}

struct Argument {
    std::unique_ptr<const Type> type;
    const Symbol* declaration;
    std::shared_ptr<const Type> shape;
    std::optional<ctfe::Value> constant;
};

struct Reader {
    const macros::TypedDefinition& definition;
    const std::vector<Argument>& inputs;
    size_t pos = 0;

    bool done() const { return pos == definition.body.size(); }

    bool take(const std::string& text) {
        if (done() || definition.body[pos].value != text) return false;
        ++pos;
        return true;
    }

    void expect(const std::string& text) {
        if (!take(text)) throw std::runtime_error("TM_TYPE: expected " + text);
    }

    std::string word() {
        if (done()) throw std::runtime_error("TM_TYPE: incomplete macro");
        return definition.body[pos++].value;
    }

    size_t index(const std::string& name) const {
        const auto& names = definition.parameters;
        auto it = std::find(names.begin(), names.end(), name);
        if (it == names.end()) throw std::runtime_error("TM_UNBOUND: " + name);
        return it - names.begin();
    }

    size_t parameter() {
        expect("(");
        auto i = index(word());
        expect(")");
        return i;
    }

    std::vector<Token> select(const std::vector<std::string>& bindings, int line, int column) {
        while (!done()) {
            bool enabled = true;
            if (take("when")) {
                if (take("known")) {
                    enabled = inputs[parameter()].constant.has_value();
                } else {
                    expect("type");
                    auto i = parameter();
                    expect("==");
                    enabled = inputs[i].type->getName() == word();
                }
            }
            expect("yield");
            std::vector<Token> tokens;
            while (!take(";")) {
                if (done()) throw std::runtime_error("TM_RESULT_TYPE: unterminated yield");
                Token token = definition.body[pos++];
                if (!enabled) continue;
                token.line = line;
                token.column = column;
                if (token.type == TokenType::IDENTIFIER && token.value == "value" &&
                    !done() && definition.body[pos].value == "(") {
                    const auto& value = inputs[parameter()].constant;
                    if (!value) throw std::runtime_error("TM_TYPE: unknown constant");
                    if (auto n = std::get_if<int32_t>(&*value)) {
                        token.type = TokenType::INTEGER_LITERAL;
                        token.value = std::to_string(*n);
                    } else {
                        token.type = TokenType::BOOLEAN_LITERAL;
                        token.value = std::get<bool>(*value) ? "true" : "false";
                    }
                } else if (token.type == TokenType::IDENTIFIER) {
                    const auto& names = definition.parameters;
                    const auto at = std::find(names.begin(), names.end(), token.value);
                    if (at != names.end()) token.value = bindings[at - names.begin()];
                }
                tokens.push_back(std::move(token));
            }
            if (enabled) {
                tokens.push_back({TokenType::END_OF_FILE, "", line, column});
                return tokens;
            }
        }
        throw std::runtime_error("TM_TYPE: no matching yield");
    }

    int64_t dimension() {
        expect("dim");
        expect("(");
        const auto& arg = inputs[index(word())];
        expect(",");
        auto axis = word();
        expect(")");
        const auto* tensor = TensorShape::tensor(arg.shape ? arg.shape.get() : arg.type.get());
        size_t i = 0;
        auto end = axis.data() + axis.size();
        auto result = std::from_chars(axis.data(), end, i);
        if (tensor && result.ec == std::errc{} && result.ptr == end && i < TensorShape::rank(*tensor)) {
            if (auto n = TensorShape::literal(tensor->typeArguments[i + 1].get())) return *n;
        }
        throw std::runtime_error("TM_SHAPE: expected static dimension");
    }
};
}
