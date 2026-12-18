#include "macro_hygiene.h"

#include "all_ast.h"
#include "ast_walk.h"
#include "enum_nodes.h"
#include "interfaces.h"
#include "macro_expander.h"
#include "type.h"

#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

struct MacroTypeAccess {
    static std::string& name(Type* t) { return t->name; }
    static Type* returnType(Type* t) { return t->returnType.get(); }
    static std::vector<std::unique_ptr<Type>>& paramTypes(Type* t) { return t->paramTypes; }
    static Type* elementType(Type* t) { return t->elementType.get(); }
    static std::vector<std::unique_ptr<Type>>& typeArgs(Type* t) { return t->typeArgs; }
    static std::vector<std::unique_ptr<Type>>& baseTypes(Type* t) { return t->baseTypes; }
};

namespace macros {

namespace {

struct Binder {
    std::string base;
    std::string newName;
    std::string* declaration = nullptr;
    std::vector<std::string*> references;
    std::vector<std::string*> bodyReferences;
    ParameterNode* parameter = nullptr;
    FunctionDeclarationNode* function = nullptr;
    bool conflict = false;
    bool marked = false;
};

class Resolver {
public:
    bool run(ProgramNode* program) {
        collectVariantNames(program);
        for (auto& statement : program->statements) declareItem(statement.get());
        for (auto& statement : program->statements) visit(statement.get());
        apply();
        return true;
    }

private:
    std::vector<Binder> binders;
    std::vector<std::map<std::string, size_t>> scopes;
    std::map<std::string, size_t> items;
    std::set<std::string> variantNames{"Some", "None", "Ok", "Err"};
    int counter = 0;
    int headerDepth = 0;

    size_t newBinder(std::string* name) {
        Binder b;
        b.base = baseName(*name);
        b.marked = hasMarks(*name);
        b.newName = b.marked ? b.base + "'h" + std::to_string(++counter) : *name;
        b.declaration = name;
        binders.push_back(std::move(b));
        return binders.size() - 1;
    }

    void bindLocal(std::string* name) {
        if (!name || name->empty() || baseName(*name) == "_") {
            if (name) *name = baseName(*name);
            return;
        }
        if (scopes.empty()) scopes.emplace_back();
        std::string key = *name;
        scopes.back()[key] = newBinder(name);
    }

    void bindItem(std::string* name) {
        if (!name || name->empty()) return;
        std::string key = *name;
        auto it = items.find(key);
        if (it != items.end()) {
            binders[it->second].references.push_back(name);
            return;
        }
        items[key] = newBinder(name);
    }

    const size_t* findLocal(const std::string& key) const {
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
            auto found = it->find(key);
            if (found != it->end()) return &found->second;
        }
        return nullptr;
    }

    void addReference(size_t id, std::string* field) {
        Binder& b = binders[id];
        if (b.parameter && headerDepth == 0) b.bodyReferences.push_back(field);
        else b.references.push_back(field);
    }

    void flagShadows(const std::string& finalName, size_t target) {
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
            bool reachedTarget = false;
            for (const auto& entry : *it) {
                if (entry.second == target) { reachedTarget = true; continue; }
                if (binders[entry.second].newName == finalName) binders[entry.second].conflict = true;
            }
            if (reachedTarget) return;
        }
    }

    void resolve(std::string* field) {
        if (!field || field->empty()) return;
        const size_t none = static_cast<size_t>(-1);
        size_t target = none;
        std::string finalName;
        if (const size_t* id = findLocal(*field)) {
            target = *id;
        }
        else {
            auto item = items.find(*field);
            if (item != items.end()) target = item->second;
        }
        if (target != none) {
            finalName = binders[target].newName;
            addReference(target, field);
        }
        else {
            if (hasMarks(*field)) *field = baseName(*field);
            finalName = *field;
        }
        flagShadows(finalName, target);
    }

    bool resolvesToExisting(const std::string& key) const {
        return findLocal(key) || items.count(key);
    }

    static void strip(std::string& s) {
        if (hasMarks(s)) s = baseName(s);
    }

    void resolveType(Type* type) {
        if (!type) return;
        resolve(&MacroTypeAccess::name(type));
        if (auto* fn = dynamic_cast<FunctionType*>(type)) {
            for (auto& p : fn->parameterTypes) resolveType(p.get());
            resolveType(fn->returnType.get());
        }
        if (auto* g = dynamic_cast<GenericType*>(type)) {
            resolveType(g->baseType.get());
            for (auto& a : g->typeArguments) resolveType(a.get());
        }
        if (auto* a = dynamic_cast<ArrayType*>(type)) resolveType(a->elementType.get());
        if (auto* p = dynamic_cast<PointerType*>(type)) resolveType(p->baseType.get());
        if (auto* p = dynamic_cast<BoxType*>(type)) resolveType(p->baseType.get());
        if (auto* p = dynamic_cast<BorrowType*>(type)) resolveType(p->baseType.get());
        if (auto* p = dynamic_cast<UnsafePointerType*>(type)) resolveType(p->baseType.get());
        if (auto* t = dynamic_cast<TupleType*>(type)) {
            for (auto& e : t->elementTypes) resolveType(e.get());
        }
        resolveType(MacroTypeAccess::returnType(type));
        for (auto& p : MacroTypeAccess::paramTypes(type)) resolveType(p.get());
        resolveType(MacroTypeAccess::elementType(type));
        for (auto& a : MacroTypeAccess::typeArgs(type)) resolveType(a.get());
        for (auto& b : MacroTypeAccess::baseTypes(type)) resolveType(b.get());
    }

    void collectVariantNames(ASTNode* root) {
        ast_walk::walk(root, nullptr, [&](ASTNode* node, std::unique_ptr<ASTNode>*) {
            if (auto* e = dynamic_cast<EnumDeclarationNode*>(node)) {
                for (auto& v : e->variants) variantNames.insert(baseName(v.name));
            }
            return true;
        });
    }

    void declareItem(ASTNode* node) {
        if (auto* attr = dynamic_cast<AttributeNode*>(node)) {
            declareItem(attr->target.get());
        }
        else if (auto* tmpl = dynamic_cast<TemplateDeclarationNode*>(node)) {
            declareItem(tmpl->declaration.get());
        }
        else if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(node)) {
            bindItem(&fn->name);
        }
        else if (auto* cls = dynamic_cast<ClassDeclarationNode*>(node)) {
            bindItem(&cls->name);
        }
        else if (auto* obj = dynamic_cast<ObjectDeclarationNode*>(node)) {
            bindItem(&obj->name);
        }
        else if (auto* en = dynamic_cast<EnumDeclarationNode*>(node)) {
            bindItem(&en->name);
            for (auto& v : en->variants) strip(v.name);
        }
        else if (auto* in = dynamic_cast<InterfaceDeclarationNode*>(node)) {
            bindItem(&in->name);
        }
        else if (auto* var = dynamic_cast<VariableDeclarationNode*>(node)) {
            bindItem(&var->name);
        }
    }

    void stripTree(ASTNode* node) {
        ast_walk::walk(node, nullptr, [&](ASTNode* n, std::unique_ptr<ASTNode>*) {
            if (auto* id = dynamic_cast<IdentifierNode*>(n)) strip(id->value);
            if (auto* call = dynamic_cast<FunctionCallNode*>(n)) strip(call->functionName);
            return true;
        });
    }

    void visitChildren(ASTNode* node) {
        ast_walk::forEachChild(node, [&](ASTNode* child, std::unique_ptr<ASTNode>*) { visit(child); });
    }

    void bindPattern(ASTNode* pattern) {
        if (!pattern) return;
        if (auto* id = dynamic_cast<IdentifierNode*>(pattern)) {
            const std::string base = baseName(id->value);
            if (base == "_" || id->value.find('.') != std::string::npos || variantNames.count(base)) {
                strip(id->value);
                return;
            }
            if (resolvesToExisting(id->value)) {
                resolve(&id->value);
                return;
            }
            bindLocal(&id->value);
            return;
        }
        if (auto* call = dynamic_cast<FunctionCallNode*>(pattern)) {
            strip(call->functionName);
            for (auto& a : call->arguments) bindPattern(a.get());
            return;
        }
        if (auto* access = dynamic_cast<AccessFieldNode*>(pattern)) {
            stripTree(access);
            return;
        }
        if (auto* method = dynamic_cast<MethodCallNode*>(pattern)) {
            strip(method->methodName);
            stripTree(method->object.get());
            for (auto& a : method->arguments) bindPattern(a.get());
            return;
        }
        if (auto* tuple = dynamic_cast<TupleExpressionNode*>(pattern)) {
            for (auto& e : tuple->elements) bindPattern(e.get());
            return;
        }
        if (auto* bin = dynamic_cast<BinaryExpressionNode*>(pattern)) {
            bindPattern(bin->left.get());
            bindPattern(bin->right.get());
            return;
        }
        visit(pattern);
    }

    void visitFunction(FunctionDeclarationNode* fn, bool local) {
        if (local) bindLocal(&fn->name);
        scopes.emplace_back();
        for (auto& p : fn->parameters) {
            auto* param = dynamic_cast<ParameterNode*>(p.get());
            if (!param) continue;
            ++headerDepth;
            resolveType(param->type.get());
            visit(param->defaultValue.get());
            --headerDepth;
            std::string key = param->name;
            size_t id = newBinder(&param->name);
            binders[id].newName = binders[id].base;
            binders[id].parameter = param;
            binders[id].function = fn;
            scopes.back()[key] = id;
        }
        resolveType(fn->returnType.get());
        if (fn->contracts) {
            ++headerDepth;
            for (auto* list : {&fn->contracts->requiresClauses, &fn->contracts->ensuresClauses,
                               &fn->contracts->invariants, &fn->contracts->decreases}) {
                for (auto& clause : *list) visit(clause.expression.get());
            }
            --headerDepth;
        }
        int savedHeader = headerDepth;
        headerDepth = 0;
        if (fn->body) visit(fn->body.get());
        headerDepth = savedHeader;
        scopes.pop_back();
    }

    void visitClassBody(ClassBodyNode* body) {
        if (!body) return;
        for (auto& f : body->fields) {
            if (auto* var = dynamic_cast<VariableDeclarationNode*>(f.get())) {
                resolveType(var->type.get());
                visit(var->initializer.get());
                strip(var->name);
            }
        }
        for (auto& m : body->methods) {
            if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(m.get())) {
                strip(fn->name);
                visitFunction(fn, false);
            }
            else {
                visit(m.get());
            }
        }
    }

    void visit(ASTNode* node) {
        if (!node) return;
        resolveType(node->type.get());

        if (auto* block = dynamic_cast<BlockNode*>(node)) {
            scopes.emplace_back();
            for (auto& s : block->statements) visit(s.get());
            scopes.pop_back();
            return;
        }
        if (auto* id = dynamic_cast<IdentifierNode*>(node)) {
            resolve(&id->value);
            return;
        }
        if (auto* attr = dynamic_cast<AttributeNode*>(node)) {
            stripTree(attr->expr.get());
            visit(attr->target.get());
            return;
        }
        if (auto* tmpl = dynamic_cast<TemplateDeclarationNode*>(node)) {
            scopes.emplace_back();
            std::map<std::string, std::string> renamed;
            for (auto& p : tmpl->templateParams) {
                std::string key = p.name;
                bindLocal(&p.name);
                resolveType(p.valueType.get());
                renamed[key] = binders.back().newName;
            }
            for (auto& name : tmpl->typeParameters) {
                auto it = renamed.find(name);
                if (it != renamed.end()) name = it->second;
                else strip(name);
            }
            visit(tmpl->declaration.get());
            scopes.pop_back();
            return;
        }
        if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(node)) {
            visitFunction(fn, !scopes.empty());
            return;
        }
        if (auto* cls = dynamic_cast<ClassDeclarationNode*>(node)) {
            if (!scopes.empty()) bindLocal(&cls->name);
            resolve(&cls->superClassName);
            for (auto& i : cls->interfaces) resolve(&i);
            scopes.emplace_back();
            for (auto& p : cls->constructorParams) {
                if (auto* param = dynamic_cast<ParameterNode*>(p.get())) {
                    resolveType(param->type.get());
                    visit(param->defaultValue.get());
                    strip(param->name);
                }
            }
            visitClassBody(dynamic_cast<ClassBodyNode*>(cls->body.get()));
            scopes.pop_back();
            return;
        }
        if (auto* obj = dynamic_cast<ObjectDeclarationNode*>(node)) {
            if (!scopes.empty()) bindLocal(&obj->name);
            visitClassBody(dynamic_cast<ClassBodyNode*>(obj->body.get()));
            return;
        }
        if (auto* en = dynamic_cast<EnumDeclarationNode*>(node)) {
            for (auto& tp : en->typeParameters) strip(tp);
            for (auto& v : en->variants) {
                strip(v.name);
                for (auto& field : v.fields) {
                    if (!field) continue;
                    strip(field->name);
                    resolveType(field->type.get());
                }
            }
            for (auto& i : en->interfaces) resolve(&i);
            for (auto& m : en->methods) {
                if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(m.get())) {
                    strip(fn->name);
                    visitFunction(fn, false);
                }
            }
            return;
        }
        if (auto* in = dynamic_cast<InterfaceDeclarationNode*>(node)) {
            for (auto& m : in->methods) {
                if (!m) continue;
                strip(m->name);
                visitFunction(m.get(), false);
            }
            return;
        }
        if (auto* var = dynamic_cast<VariableDeclarationNode*>(node)) {
            resolveType(var->type.get());
            visit(var->initializer.get());
            if (var->isField) strip(var->name);
            else if (!scopes.empty()) bindLocal(&var->name);
            return;
        }
        if (auto* call = dynamic_cast<FunctionCallNode*>(node)) {
            resolve(&call->functionName);
            for (auto& t : call->explicitTypeArgs) resolveType(t.get());
            for (auto& a : call->arguments) visit(a.get());
            return;
        }
        if (auto* named = dynamic_cast<AssignmentExpressionNode*>(node)) {
            if (named->isNamedArgument) {
                if (auto* id = dynamic_cast<IdentifierNode*>(named->left.get())) strip(id->value);
                visit(named->right.get());
                return;
            }
            visitChildren(node);
            return;
        }
        if (auto* method = dynamic_cast<MethodCallNode*>(node)) {
            strip(method->methodName);
            visitChildren(node);
            return;
        }
        if (auto* access = dynamic_cast<AccessFieldNode*>(node)) {
            visit(access->base.get());
            stripTree(access->field.get());
            return;
        }
        if (auto* creation = dynamic_cast<ClassInstanceCreationNode*>(node)) {
            resolve(&creation->className);
            for (auto& t : creation->templateArgs) resolveType(t.get());
            for (auto& a : creation->arguments) visit(a.get());
            return;
        }
        if (auto* arrayCreation = dynamic_cast<ArrayCreationExpressionNode*>(node)) {
            resolve(&arrayCreation->typeName);
            visitChildren(node);
            return;
        }
        if (auto* arrayNode = dynamic_cast<ArrayCreationNode*>(node)) {
            resolveType(arrayNode->arrayType.get());
            visitChildren(node);
            return;
        }
        if (auto* assign = dynamic_cast<AssignmentNode*>(node)) {
            resolve(&assign->name);
            visit(assign->expression.get());
            return;
        }
        if (auto* destructuring = dynamic_cast<DestructuringAssignmentNode*>(node)) {
            visit(destructuring->value.get());
            for (auto& target : destructuring->targets) {
                if (baseName(target.name) == "_") { strip(target.name); continue; }
                if (resolvesToExisting(target.name)) resolve(&target.name);
                else bindLocal(&target.name);
            }
            return;
        }
        if (auto* loop = dynamic_cast<ForStatementNode*>(node)) {
            visit(loop->iterableExpr.get());
            visit(loop->tokenStream.get());
            scopes.emplace_back();
            if (!loop->tokenValue.empty()) bindLocal(&loop->tokenValue);
            bindLocal(&loop->variable);
            visit(loop->body.get());
            scopes.pop_back();
            return;
        }
        if (auto* map = dynamic_cast<MapStatementNode*>(node)) {
            visit(map->iterableExpr.get());
            scopes.emplace_back();
            bindLocal(&map->variable);
            visit(map->body.get());
            scopes.pop_back();
            return;
        }
        if (auto* pmap = dynamic_cast<PMapStatementNode*>(node)) {
            visit(pmap->iterableExpr.get());
            scopes.emplace_back();
            bindLocal(&pmap->variable);
            visit(pmap->body.get());
            scopes.pop_back();
            return;
        }
        if (auto* filter = dynamic_cast<FilterStatementNode*>(node)) {
            visit(filter->iterableExpr.get());
            scopes.emplace_back();
            bindLocal(&filter->variable);
            visit(filter->body.get());
            scopes.pop_back();
            return;
        }
        if (auto* reduce = dynamic_cast<ReduceStatementNode*>(node)) {
            visit(reduce->iterableExpr.get());
            visit(reduce->initialValue.get());
            scopes.emplace_back();
            bindLocal(&reduce->variable);
            if (hasMarks(reduce->accumulatorVariable)) bindLocal(&reduce->accumulatorVariable);
            visit(reduce->body.get());
            scopes.pop_back();
            return;
        }
        if (auto* lambda = dynamic_cast<LambdaExpressionNode*>(node)) {
            for (auto& capture : lambda->captureVariables) resolve(&capture);
            scopes.emplace_back();
            for (auto& a : lambda->arguments) {
                if (auto* param = dynamic_cast<ParameterNode*>(a.get())) {
                    resolveType(param->type.get());
                    bindLocal(&param->name);
                }
                else if (auto* id = dynamic_cast<IdentifierNode*>(a.get())) {
                    bindLocal(&id->value);
                }
            }
            int savedHeader = headerDepth;
            headerDepth = 0;
            visit(lambda->body.get());
            headerDepth = savedHeader;
            scopes.pop_back();
            return;
        }
        if (auto* match = dynamic_cast<MatchExpressionNode*>(node)) {
            visit(match->expression.get());
            for (size_t i = 0; i < match->cases.size(); ++i) {
                scopes.emplace_back();
                bindPattern(match->cases[i].first.get());
                if (i < match->alternatives.size()) {
                    for (auto& alt : match->alternatives[i]) bindPattern(alt.get());
                }
                if (i < match->guards.size()) visit(match->guards[i].get());
                visit(match->cases[i].second.get());
                scopes.pop_back();
            }
            return;
        }
        if (auto* cast = dynamic_cast<CastingExpressionNode*>(node)) {
            visit(cast->expression.get());
            visit(cast->typeNode.get());
            return;
        }
        if (auto* expr = dynamic_cast<ExpressionNode*>(node)) {
            strip(expr->value);
        }
        visitChildren(node);
    }

    void apply() {
        for (auto& b : binders) {
            if (b.conflict && b.newName == b.base) {
                b.newName = b.base + "'s" + std::to_string(++counter);
                if (b.parameter) b.parameter->externalName = b.base;
            }
            if (b.declaration) *b.declaration = b.newName;
            for (auto* r : b.references) *r = b.newName;
            for (auto* r : b.bodyReferences) *r = b.newName;
        }
    }
};

void sweepType(Type* type) {
    if (!type) return;
    if (hasMarks(MacroTypeAccess::name(type))) MacroTypeAccess::name(type) = baseName(MacroTypeAccess::name(type));
    if (auto* fn = dynamic_cast<FunctionType*>(type)) {
        for (auto& p : fn->parameterTypes) sweepType(p.get());
        sweepType(fn->returnType.get());
    }
    if (auto* g = dynamic_cast<GenericType*>(type)) {
        sweepType(g->baseType.get());
        for (auto& a : g->typeArguments) sweepType(a.get());
    }
    if (auto* a = dynamic_cast<ArrayType*>(type)) sweepType(a->elementType.get());
    if (auto* t = dynamic_cast<TupleType*>(type)) {
        for (auto& e : t->elementTypes) sweepType(e.get());
    }
    sweepType(MacroTypeAccess::returnType(type));
    for (auto& p : MacroTypeAccess::paramTypes(type)) sweepType(p.get());
    sweepType(MacroTypeAccess::elementType(type));
    for (auto& a : MacroTypeAccess::typeArgs(type)) sweepType(a.get());
}

void sweep(std::string& s) {
    if (hasMarks(s)) s = baseName(s);
}

void sweepLeftovers(ASTNode* root) {
    ast_walk::walk(root, nullptr, [](ASTNode* n, std::unique_ptr<ASTNode>*) {
        sweepType(n->type.get());
        if (auto* x = dynamic_cast<IdentifierNode*>(n)) sweep(x->value);
        if (auto* x = dynamic_cast<ExpressionNode*>(n)) sweep(x->value);
        if (auto* x = dynamic_cast<FunctionCallNode*>(n)) sweep(x->functionName);
        if (auto* x = dynamic_cast<MethodCallNode*>(n)) sweep(x->methodName);
        if (auto* x = dynamic_cast<ForStatementNode*>(n)) { sweep(x->variable); sweep(x->tokenValue); }
        if (auto* x = dynamic_cast<MapStatementNode*>(n)) sweep(x->variable);
        if (auto* x = dynamic_cast<PMapStatementNode*>(n)) sweep(x->variable);
        if (auto* x = dynamic_cast<FilterStatementNode*>(n)) sweep(x->variable);
        if (auto* x = dynamic_cast<ReduceStatementNode*>(n)) { sweep(x->variable); sweep(x->accumulatorVariable); }
        if (auto* x = dynamic_cast<VariableDeclarationNode*>(n)) { sweep(x->name); sweepType(x->type.get()); }
        if (auto* x = dynamic_cast<ParameterNode*>(n)) { sweep(x->name); sweepType(x->type.get()); }
        if (auto* x = dynamic_cast<FunctionDeclarationNode*>(n)) { sweep(x->name); sweepType(x->returnType.get()); }
        if (auto* x = dynamic_cast<ClassDeclarationNode*>(n)) { sweep(x->name); sweep(x->superClassName); }
        if (auto* x = dynamic_cast<ObjectDeclarationNode*>(n)) sweep(x->name);
        if (auto* x = dynamic_cast<ClassInstanceCreationNode*>(n)) sweep(x->className);
        if (auto* x = dynamic_cast<ArrayCreationExpressionNode*>(n)) sweep(x->typeName);
        if (auto* x = dynamic_cast<AssignmentNode*>(n)) sweep(x->name);
        if (auto* x = dynamic_cast<LambdaExpressionNode*>(n)) { for (auto& c : x->captureVariables) sweep(c); }
        if (auto* x = dynamic_cast<DestructuringAssignmentNode*>(n)) { for (auto& t : x->targets) sweep(t.name); }
        if (auto* x = dynamic_cast<EnumDeclarationNode*>(n)) sweep(x->name);
        if (auto* x = dynamic_cast<InterfaceDeclarationNode*>(n)) sweep(x->name);
        return true;
    });
}

}

bool resolveHygiene(ASTNode* program) {
    auto* root = dynamic_cast<ProgramNode*>(program);
    if (!root || registry().nextMark == 1) return true;
    Resolver resolver;
    resolver.run(root);
    sweepLeftovers(root);
    return true;
}

}
