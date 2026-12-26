#pragma once

#include "integer_literal.h"
#include "all_ast.h"
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ctfe {
using Value = std::variant<int32_t, bool>;
using Env = std::unordered_map<std::string, Value>;
using Functions = std::unordered_map<std::string, FunctionDeclarationNode*>;

class Evaluator {
    const Functions& functions;
    const Env& globals;
    struct Frame {
        const FunctionDeclarationNode* function;
        std::vector<Value> arguments;
    };
    std::vector<Frame> stack;
    size_t remaining = 100000;

    void step() {
        if (!remaining) throw std::runtime_error("CE_BUDGET: exceeded 100000 evaluation steps");
        --remaining;
    }

    static int32_t checked(int64_t n) {
        if (n < INT32_MIN || n > INT32_MAX) throw std::runtime_error("CE_OVERFLOW");
        return static_cast<int32_t>(n);
    }

    static int64_t integer(Value v) {
        if (auto n = std::get_if<int32_t>(&v)) return *n;
        throw std::runtime_error("CE_NONCONST: expected Int");
    }

    static bool boolean(Value v) {
        if (auto b = std::get_if<bool>(&v)) return *b;
        throw std::runtime_error("CE_NONCONST: expected Boolean");
    }

    static Value literal(const ValueNode& node) {
        if (node.valueType == TokenType::BOOLEAN_LITERAL) return node.value == "true";
        if (node.valueType != TokenType::INTEGER_LITERAL && node.valueType != TokenType::BINARY_LITERAL &&
            node.valueType != TokenType::HEX_LITERAL && node.valueType != TokenType::OCTAL_LITERAL)
            throw std::runtime_error("CE_NONCONST: unsupported literal");
        try {
            const IntegerLiteral literal(node.valueType, node.value);
            return checked(std::stoll(literal.digits, nullptr, literal.base));
        } catch (const std::out_of_range&) {
            throw std::runtime_error("CE_OVERFLOW");
        } catch (const std::invalid_argument&) {
            throw std::runtime_error("CE_NONCONST: invalid integer literal");
        }
    }

    Value binary(const BinaryExpressionNode& node, const Env& env) {
        const auto& op = node.op;
        auto left = expression(node.left.get(), env);
        if (op == "and" || op == "&&") return boolean(left) && boolean(expression(node.right.get(), env));
        if (op == "or" || op == "||") return boolean(left) || boolean(expression(node.right.get(), env));
        auto right = expression(node.right.get(), env);
        if (op == "==") return left == right;
        if (op == "!=") return left != right;
        const auto a = integer(left), b = integer(right);
        if (op == "<") return a < b;
        if (op == ">") return a > b;
        if (op == "<=") return a <= b;
        if (op == ">=") return a >= b;
        if (op == "+") return checked(a + b);
        if (op == "-") return checked(a - b);
        if (op == "*") return checked(a * b);
        if (op == "/" || op == "%") {
            if (!b) throw std::runtime_error("CE_DIV_ZERO");
            return checked(op == "/" ? a / b : a % b);
        }
        throw std::runtime_error("CE_NONCONST: unsupported operator " + op);
    }

    std::optional<Value> block(const BlockNode& body, Env env) {
        if (body.isUnsafeContext || body.isUnatomic) throw std::runtime_error("CE_EFFECT: unsafe block");
        for (auto& statement : body.statements) {
            step();
            auto* node = statement.get();
            if (auto* ret = dynamic_cast<ReturnStatementNode*>(node)) {
                return expression(ret->expression.get(), env);
            } else if (auto* local = dynamic_cast<VariableDeclarationNode*>(node)) {
                env[local->name] = expression(local->initializer.get(), env);
            } else if (auto* branch = dynamic_cast<IfStatementNode*>(node)) {
                auto& selected = boolean(expression(branch->condition.get(), env))
                    ? branch->thenBlock : branch->elseBlock;
                if (selected) {
                    if (auto result = block(*selected, env)) return result;
                }
            } else if (auto* scope = dynamic_cast<BlockNode*>(node)) {
                if (auto result = block(*scope, env)) return result;
            } else {
                expression(node, env);
            }
        }
        return std::nullopt;
    }

    Value call(const FunctionCallNode& node, const Env& env) {
        const auto& name = node.functionName;
        if (name == "$constexpr" && node.arguments.size() == 1)
            return expression(node.arguments.front().get(), env);
        auto found = functions.find(name);
        if (found == functions.end()) throw std::runtime_error("CE_EFFECT: " + name);
        const auto& fn = *found->second;
        if (fn.isExternal || fn.isIntrinsic || fn.isUnsafe || fn.isAsync || !fn.body)
            throw std::runtime_error("CE_EFFECT: " + name);
        if (!fn.isConstexpr) throw std::runtime_error("CE_NOT_ELIGIBLE: " + name);
        if (fn.parameters.size() != node.arguments.size()) throw std::runtime_error("CE_NONCONST: arity");
        Frame frame{&fn, {}};
        for (const auto& arg : node.arguments) frame.arguments.push_back(expression(arg.get(), env));
        for (const auto& active : stack) {
            if (active.function == &fn && active.arguments == frame.arguments) {
                std::string path;
                for (const auto& entry : stack) path += entry.function->name + " -> ";
                throw std::runtime_error("CE_CYCLE: " + path + name);
            }
        }
        if (stack.size() >= 64) throw std::runtime_error("CE_DEPTH: exceeded 64 calls at " + name);
        Env locals = globals;
        for (size_t i = 0; i < node.arguments.size(); ++i) {
            auto* param = dynamic_cast<ParameterNode*>(fn.parameters[i].get());
            if (!param) throw std::runtime_error("CE_NONCONST: unsupported parameter");
            locals[param->name] = frame.arguments[i];
        }
        stack.push_back(std::move(frame));
        auto result = block(*fn.body, std::move(locals));
        stack.pop_back();
        if (!result) throw std::runtime_error("CE_NONCONST: no return value from " + name);
        return *result;
    }

public:
    Evaluator(const Functions& declarations, const Env& globalValues)
        : functions(declarations), globals(globalValues) {}

    Value expression(ASTNode* node, const Env& env) {
        step();
        if (auto* v = dynamic_cast<ValueNode*>(node)) return literal(*v);
        if (auto* id = dynamic_cast<IdentifierNode*>(node)) {
            auto found = env.find(id->value);
            if (found == env.end()) throw std::runtime_error("CE_NONCONST: " + id->value);
            return found->second;
        }
        if (auto* op = dynamic_cast<BinaryExpressionNode*>(node)) return binary(*op, env);
        if (auto* fn = dynamic_cast<FunctionCallNode*>(node)) return call(*fn, env);
        if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) {
            if (unary->op == "-") {
                auto* number = dynamic_cast<ValueNode*>(unary->expression.get());
                if (number && number->valueType == TokenType::INTEGER_LITERAL && number->value == "2147483648")
                    return int32_t{INT32_MIN};
            }
            auto operand = expression(unary->expression.get(), env);
            if (unary->op == "!") return !boolean(operand);
            if (unary->op == "-") return checked(-integer(operand));
            if (unary->op == "+") return operand;
        }
        throw std::runtime_error("CE_EFFECT: unsupported operation");
    }
};

inline Value evaluate(ASTNode* node, const Env& env, const Functions& functions, const Env& globals = {}) {
    return Evaluator(functions, globals).expression(node, env);
}
}
