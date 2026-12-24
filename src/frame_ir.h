#pragma once

#include "ast_walk.h"
#include "frame_analysis.h"
#include <stdexcept>
#include <vector>

namespace frame {
namespace ir {

using Declaration = const FunctionDeclarationNode*;
using Numbers = std::map<Declaration, size_t>;
using Locations = std::map<std::string, size_t>;

inline bool integer(const Type* t) {
    return t && t->isBasicType() && t->getName() == "Int";
}

inline bool scalar(ParameterNode* p) {
    auto* b = p ? dynamic_cast<BorrowType*>(p->type.get()) : nullptr;
    return b && b->isMutableBorrow && integer(b->baseType.get());
}

class Encoder {
    const Numbers& numbers;
    const Bindings& targets;
    bool candidate;
    std::set<Declaration> active;
    std::string text;
    size_t count = 0;

    void emit(const std::string& token) {
        if (++count > 4096) throw std::runtime_error("frame IR exceeds checker limit");
        if (!text.empty()) text += ' ';
        text += token;
    }

    void write(ASTNode* target, const Locations& locals) {
        auto* id = dynamic_cast<IdentifierNode*>(target);
        if (!id || !locals.count(id->value)) return emit("u");
        emit("w:" + std::to_string(locals.at(id->value)));
    }

    const std::string* actual(ASTNode* arg) const {
        if (candidate) return mutableArgument(arg);
        ASTNode* value = nullptr;
        if (auto* a = dynamic_cast<UnaryExpressionNode*>(arg)) {
            if (a->op == "&mut") value = a->expression.get();
        } else if (auto* b = dynamic_cast<PrefixExpressionNode*>(arg)) {
            if (b->op == "&mut") value = b->expression.get();
        }
        auto* id = dynamic_cast<IdentifierNode*>(value);
        return id ? &id->value : nullptr;
    }

    std::vector<ASTNode*> children(ASTNode* n) const {
        std::vector<ASTNode*> result;
        if (candidate) {
            ast_walk::forEachChild(n, [&](ASTNode* child, std::unique_ptr<ASTNode>*) { result.push_back(child); });
        } else if (auto* block = dynamic_cast<BlockNode*>(n)) {
            for (auto& stmt : block->statements) result.push_back(stmt.get());
        } else if (auto* call = dynamic_cast<FunctionCallNode*>(n)) {
            for (auto& arg : call->arguments) result.push_back(arg.get());
        } else if (auto* branch = dynamic_cast<IfStatementNode*>(n)) {
            result = {branch->condition.get(), branch->thenBlock.get()};
            if (branch->elseBlock) result.push_back(branch->elseBlock.get());
        } else if (auto* binary = dynamic_cast<BinaryExpressionNode*>(n)) {
            result = {binary->left.get(), binary->right.get()};
        } else if (auto* assignment = dynamic_cast<AssignmentExpressionNode*>(n)) {
            result = {assignment->left.get(), assignment->right.get()};
        } else if (auto* local = dynamic_cast<VariableDeclarationNode*>(n)) {
            if (local->initializer) result.push_back(local->initializer.get());
        } else if (auto* ret = dynamic_cast<ReturnStatementNode*>(n)) {
            if (ret->expression) result.push_back(ret->expression.get());
        } else if (auto* pre = dynamic_cast<PrefixExpressionNode*>(n)) {
            result.push_back(pre->expression.get());
        } else if (auto* post = dynamic_cast<PostfixExpressionNode*>(n)) {
            result.push_back(post->expression.get());
        } else if (auto* unary = dynamic_cast<UnaryExpressionNode*>(n)) {
            result.push_back(unary->expression.get());
        }
        return result;
    }

    void call(FunctionCallNode& node, const std::vector<ASTNode*>& args, Locations& locals, size_t depth) {
        auto binding = targets.find(&node);
        if (binding == targets.end() || dynamic_cast<PipelineCallNode*>(&node)) return emit("u");
        auto* target = binding->second;
        if (!numbers.count(target) || args.size() != target->parameters.size()) return emit("u");
        size_t formal = args.size(), location = 0;
        emit("s");
        for (size_t i = 0; i < args.size(); ++i) {
            auto* param = dynamic_cast<ParameterNode*>(target->parameters[i].get());
            if (param && integer(param->type.get())) {
                visit(args[i], locals, depth + 1);
            } else {
                const auto* name = actual(args[i]);
                if (!scalar(param) || !name || !locals.count(*name) || formal != args.size()) {
                    emit("u");
                } else {
                    formal = i;
                    location = locals.at(*name);
                    emit("s");
                }
            }
            emit(";");
        }
        if (formal == args.size()) return;
        if (active.count(target)) {
            emit("u");
        } else {
            body(target, formal, depth + 1);
            emit("c:" + std::to_string(numbers.at(target)) + ":" + std::to_string(formal) +
                 ":" + std::to_string(location));
        }
        emit(";");
    }

    void visit(ASTNode* node, Locations& locals, size_t depth) {
        if (depth > 256) throw std::runtime_error("frame IR nesting limit");
        if (!node || node->contracts) return emit("u");
        if (auto* id = dynamic_cast<IdentifierNode*>(node)) return emit(locals.count(id->value) ? "s" : "u");
        if (dynamic_cast<ValueNode*>(node)) return emit("s");
        auto parts = children(node);
        if (auto* f = dynamic_cast<FunctionCallNode*>(node)) return call(*f, parts, locals, depth);
        if (dynamic_cast<IfStatementNode*>(node)) {
            if (parts.size() != 2 && parts.size() != 3) return emit("u");
            for (auto* child : parts) visit(child, locals, depth + 1);
            if (parts.size() == 2) emit("s");
            emit("b");
            return emit(";");
        }
        ASTNode* target = nullptr;
        bool unsupported = false;
        if (auto* d = dynamic_cast<VariableDeclarationNode*>(node)) {
            unsupported = !integer(d->type.get()) || !locals.emplace(d->name, locals.size()).second;
            target = d;
        } else if (auto* a = dynamic_cast<AssignmentExpressionNode*>(node)) {
            target = a->left.get();
        } else if (auto* p = dynamic_cast<PostfixExpressionNode*>(node)) {
            if (p->op != "++" && p->op != "--") return emit("u");
            target = p->expression.get();
        } else if (auto* p = dynamic_cast<PrefixExpressionNode*>(node)) {
            if (p->op != "++" && p->op != "--") return emit("u");
            target = p->expression.get();
        } else if (auto* u = dynamic_cast<UnaryExpressionNode*>(node)) {
            if (u->op == "++" || u->op == "--") target = u->expression.get();
            else if (u->op != "+" && u->op != "-" && u->op != "!" && u->op != "~") return emit("u");
        } else if (!dynamic_cast<BlockNode*>(node) && !dynamic_cast<BinaryExpressionNode*>(node) &&
                   !dynamic_cast<ReturnStatementNode*>(node)) {
            return emit("u");
        }
        if (parts.empty()) emit("s");
        for (size_t i = 0; i < parts.size(); ++i) {
            visit(parts[i], locals, depth + 1);
            if (i) emit(";");
        }
        if (target) {
            if (unsupported) emit("u");
            else if (auto* d = dynamic_cast<VariableDeclarationNode*>(target)) {
                emit("w:" + std::to_string(locals.at(d->name)));
            } else write(target, locals);
            emit(";");
        }
    }

    void body(Declaration f, size_t index, size_t depth) {
        if (!f->body || f->isExternal || f->isIntrinsic || f->isUnsafe || f->isAsync ||
            f->isSpecification) return emit("u");
        Locations locals;
        for (size_t i = 0; i < f->parameters.size(); ++i) {
            auto* p = dynamic_cast<ParameterNode*>(f->parameters[i].get());
            if (!p || !(i == index ? scalar(p) : integer(p->type.get())) ||
                !locals.emplace(p->name, i).second) return emit("u");
        }
        active.insert(f);
        visit(f->body.get(), locals, depth);
        active.erase(f);
    }

public:
    Encoder(const Numbers& numbers, const Bindings& targets, bool candidate)
        : numbers(numbers), targets(targets), candidate(candidate) {}

    std::string encode(Declaration f, size_t index) {
        body(f, index, 0);
        return text;
    }

    size_t size() const { return count; }
};
}

inline std::string exportIR(ProgramNode& root, const Summaries& frames, const Bindings& targets,
                            std::string& expected) {
    ir::Numbers numbers;
    for (auto& stmt : root.statements) {
        if (auto* f = dynamic_cast<FunctionDeclarationNode*>(stmt.get())) numbers.emplace(f, numbers.size());
    }
    std::string output;
    expected.clear();
    for (auto& stmt : root.statements) {
        auto* f = dynamic_cast<FunctionDeclarationNode*>(stmt.get());
        if (!f) continue;
        for (size_t i = 0; i < f->parameters.size(); ++i) {
            auto it = frames.find({f, i});
            if (it == frames.end() || !ir::scalar(dynamic_cast<ParameterNode*>(f->parameters[i].get()))) continue;
            const auto& summary = it->second;
            if (summary.declaration != f || summary.argument != i)
                throw std::runtime_error("frame summary binding mismatch");
            ir::Encoder source(numbers, targets, false), candidate(numbers, targets, true);
            const auto left = source.encode(f, i);
            const auto right = candidate.encode(f, i);
            if (left != right) throw std::runtime_error("frame IR structure mismatch");
            const auto id = std::to_string(numbers.at(f)) + " " + std::to_string(i) + " ";
            output += "F1 " + id + std::to_string(source.size()) + " " + summary.status() + " " +
                      left + " | " + right + "\n";
            expected += "OK " + id + summary.status() + "\n";
        }
    }
    return output;
}
}
