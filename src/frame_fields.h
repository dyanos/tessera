#pragma once
#include "ast_walk.h"
#include "frame_analysis.h"

namespace frame {
struct Fields {
    using Path = std::pair<const VariableDeclarationNode*, const ParameterNode*>;
    std::map<Path, std::string> keys;
    std::map<const VariableDeclarationNode*, std::vector<std::string>> initial;
    std::map<const ASTNode*, std::string> reads;
    std::map<const FunctionCallNode*, std::set<std::string>> changed;
    std::map<const FunctionCallNode*, std::map<std::string, std::string>> reports;

    static bool literal(ASTNode* n) {
        auto* v = dynamic_cast<ValueNode*>(n);
        return v && v->valueType == TokenType::INTEGER_LITERAL && v->getType()->getName() == "Int";
    }

    static bool fresh(ClassInstanceCreationNode* init, ClassDeclarationNode& type) {
        if (!init || init->className != type.name || init->arguments.size() != type.constructorParams.size())
            return false;
        for (auto& arg : init->arguments) if (!literal(arg.get())) return false;
        return true;
    }

    static bool stores(const FunctionDeclarationNode& f, ClassDeclarationNode& type,
                       std::set<std::string>& writes) {
        if (f.isUnsafe || f.isExternal || f.isAsync || f.isSpecification || f.isIntrinsic ||
            !f.body || f.parameters.size() != 1 || f.contracts) return false;
        auto* p = dynamic_cast<ParameterNode*>(f.parameters.front().get());
        auto* t = p ? dynamic_cast<BorrowType*>(p->type.get()) : nullptr;
        if (!t || !t->isMutableBorrow || t->baseType->getName() != type.name) return false;
        std::set<std::string> objects{p->name};
        for (auto& stmt : f.body->statements) {
            if (auto* d = dynamic_cast<VariableDeclarationNode*>(stmt.get())) {
                if (!objects.insert(d->name).second ||
                    !fresh(dynamic_cast<ClassInstanceCreationNode*>(d->initializer.get()), type)) return false;
                continue;
            }
            auto* a = dynamic_cast<AssignmentExpressionNode*>(stmt.get());
            if (!a || a->op != "=" || !literal(a->right.get())) return false;
            auto* access = dynamic_cast<AccessFieldNode*>(a->left.get());
            if (!access) return false;
            auto* base = dynamic_cast<IdentifierNode*>(access->base.get());
            auto* field = dynamic_cast<IdentifierNode*>(access->field.get());
            if (!base || !field || !objects.count(base->value)) return false;
            if (base->value == p->name) writes.insert(field->value);
        }
        return true;
    }

    void analyze(ProgramNode& root, FunctionDeclarationNode& f, const Bindings& bindings,
                 std::set<std::string>& tracked) {
        if (!f.parameters.empty() || f.contracts) return;
        std::map<std::string, VariableDeclarationNode*> objects;
        std::map<std::string, ClassDeclarationNode*> types;
        for (auto& stmt : f.body->statements) {
            if (auto* d = dynamic_cast<VariableDeclarationNode*>(stmt.get())) {
                auto* init = dynamic_cast<ClassInstanceCreationNode*>(d->initializer.get());
                if (!init || objects.count(d->name)) return;
                ClassDeclarationNode* type = nullptr;
                for (auto& item : root.statements) {
                    auto* c = dynamic_cast<ClassDeclarationNode*>(item.get());
                    if (c && c->name == init->className) {
                        if (type) return;
                        type = c;
                    }
                }
                if (!type || type->isExternal || !type->superClassName.empty() || !fresh(init, *type)) return;
                auto* body = dynamic_cast<ClassBodyNode*>(type->body.get());
                if (body && (!body->fields.empty() || !body->methods.empty())) return;
                for (auto& param : type->constructorParams) {
                    auto* field = dynamic_cast<ParameterNode*>(param.get());
                    if (!field || !field->type || !field->type->isBasicType() ||
                        field->type->getName() != "Int") return;
                    auto key = "#field!" + std::to_string(keys.size());
                    keys[{d, field}] = key;
                    initial[d].push_back(key);
                }
                objects[d->name] = d;
                types[d->name] = type;
                continue;
            }
            if (auto* ret = dynamic_cast<ReturnStatementNode*>(stmt.get())) {
                if (!literal(ret->expression.get())) return;
                continue;
            }
            auto* call = dynamic_cast<FunctionCallNode*>(stmt.get());
            if (!call || dynamic_cast<PipelineCallNode*>(call) || call->arguments.size() != 1) return;
            auto* arg = call->arguments.front().get();
            if (call->functionName == "assert") {
                auto* test = dynamic_cast<BinaryExpressionNode*>(arg);
                if (!test || test->op != "==" || !literal(test->right.get())) return;
                auto* access = dynamic_cast<AccessFieldNode*>(test->left.get());
                if (!access) return;
                auto* base = dynamic_cast<IdentifierNode*>(access->base.get());
                auto* field = dynamic_cast<IdentifierNode*>(access->field.get());
                if (!base || !field || !objects.count(base->value)) return;
                for (auto& param : types.at(base->value)->constructorParams) {
                    auto* p = static_cast<ParameterNode*>(param.get());
                    if (p->name == field->value) reads[access] = keys.at({objects.at(base->value), p});
                }
                if (!reads.count(access)) return;
                continue;
            }
            auto* name = mutableArgument(arg);
            if (!name || !objects.count(*name)) return;
            auto& type = *types.at(*name);
            std::set<std::string> writes;
            auto it = bindings.find(call);
            bool known = it != bindings.end() && stores(*it->second, type, writes);
            for (auto& param : type.constructorParams) {
                auto* p = static_cast<ParameterNode*>(param.get());
                reports[call][p->name] = !known ? "UNKNOWN" : writes.count(p->name) ? "MAY_WRITE" : "NO_WRITE";
                if (!known || writes.count(p->name))
                    changed[call].insert(keys.at({objects.at(*name), p}));
            }
        }
        for (auto& item : objects) tracked.insert(item.first);
    }
};
}
