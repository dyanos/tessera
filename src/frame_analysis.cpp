#include "frame_analysis.h"
#include "ast_walk.h"
#include <set>

namespace frame {
const char* Summary::status() const {
    if (!reason.empty() || escape) return "UNKNOWN";
    return write ? "MAY_WRITE" : "NO_WRITE";
}

void Summary::reject(int line, const std::string& why) {
    if (!reason.empty()) return;
    unsupported = line;
    reason = why;
}

static bool integer(const Type* t) {
    return t && t->isBasicType() && t->getName() == "Int";
}

bool isMutableBorrow(ASTNode* node) {
    if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) return prefix->op == "&mut";
    if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) return unary->op == "&mut";
    return false;
}

const std::string* mutableArgument(ASTNode* node) {
    ASTNode* operand = nullptr;
    if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) {
        if (prefix->op == "&mut") operand = prefix->expression.get();
    }
    else if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) {
        if (unary->op == "&mut") operand = unary->expression.get();
    }
    auto* id = dynamic_cast<IdentifierNode*>(operand);
    return id ? &id->value : nullptr;
}

Caller::Caller(FunctionDeclarationNode& f, const std::set<std::string>& objects) {
    std::set<std::string> parameters, shadowed;
    std::set<ASTNode*> arguments, statements, evaluated, executedBlocks;
    std::set<std::string> referenced;
    ast_walk::walk(f.body.get(), nullptr, [&](ASTNode* n, auto*) {
        if (dynamic_cast<LambdaExpressionNode*>(n)) return false;
        if (auto* id = dynamic_cast<IdentifierNode*>(n)) referenced.insert(id->value);
        return true;
    });
    auto reject = [&](ASTNode* n, const std::string& why, const std::string* name = nullptr) {
        if (name) untracked.insert(*name);
        else unknownStorage = true;
        if (!reason.empty()) return;
        unsafeLine = n->line;
        reason = why;
    };
    auto rejectStore = [&](ASTNode* n, ASTNode* target, const std::string& why) {
        auto* id = dynamic_cast<IdentifierNode*>(target);
        reject(n, why, id ? &id->value : nullptr);
    };
    for (auto& param : f.parameters) {
        auto* p = dynamic_cast<ParameterNode*>(param.get());
        if (p) parameters.insert(p->name);
        if (p && p->type && p->type->getKind() == Type::Kind::MUTABLE_BORROW) {
            referenced.insert(p->name);
        }
    }
    std::set<std::string> seen = parameters;
    executedBlocks.insert(f.body.get());
    ast_walk::walk(f.body.get(), nullptr, [&](ASTNode* n, auto*) {
        bool active = evaluated.count(n) != 0;
        if (auto* block = dynamic_cast<BlockNode*>(n)) {
            for (auto& stmt : block->statements) {
                statements.insert(stmt.get());
                if (executedBlocks.count(block)) {
                    evaluated.insert(stmt.get());
                    if (dynamic_cast<BlockNode*>(stmt.get())) executedBlocks.insert(stmt.get());
                }
            }
        } else if (auto* decl = dynamic_cast<VariableDeclarationNode*>(n)) {
            if (!seen.insert(decl->name).second) shadowed.insert(decl->name);
            if (decl->isMutable && integer(decl->type.get())) locals.insert(decl->name);
            if (active) evaluated.insert(decl->initializer.get());
        } else if (auto* call = dynamic_cast<FunctionCallNode*>(n)) {
            for (auto& arg : call->arguments) {
                if (active && !dynamic_cast<PipelineCallNode*>(n) && call->functionName != "assert") {
                    arguments.insert(arg.get());
                    evaluated.insert(arg.get());
                }
            }
        } else if (auto* branch = dynamic_cast<IfStatementNode*>(n)) {
            if (active && statements.count(n)) {
                executedBlocks.insert(branch->thenBlock.get());
                executedBlocks.insert(branch->elseBlock.get());
            }
        } else if (auto* loop = dynamic_cast<WhileStatementNode*>(n)) {
            if (active && statements.count(n)) executedBlocks.insert(loop->body.get());
        } else if (auto* loop = dynamic_cast<ForStatementNode*>(n)) {
            shadowed.insert(loop->variable);
            if (active && statements.count(n) && loop->isRange && !loop->tokenStream)
                executedBlocks.insert(loop->body.get());
        } else if (auto* ret = dynamic_cast<ReturnStatementNode*>(n)) {
            if (active) evaluated.insert(ret->expression.get());
        } else if (auto* a = dynamic_cast<AssignmentExpressionNode*>(n)) {
            if (!active || !statements.count(n)) rejectStore(n, a->left.get(), "nested assignment");
            if (active && a->op == "=") evaluated.insert(a->right.get());
        } else if (auto* lambda = dynamic_cast<LambdaExpressionNode*>(n)) {
            if (lambda->capturesByReference) {
                auto capture = [&](const std::string& name) {
                    if (referenced.count(name)) reject(n, "reference capture", &name);
                };
                ast_walk::walk(lambda->body.get(), nullptr, [&](ASTNode* child, auto*) {
                    if (auto* id = dynamic_cast<IdentifierNode*>(child)) capture(id->value);
                    if (auto* store = dynamic_cast<AssignmentNode*>(child)) capture(store->name);
                    if (auto* multi = dynamic_cast<DestructuringAssignmentNode*>(child))
                        for (const auto& target : multi->targets) capture(target.name);
                    return true;
                });
            }
            return false;
        } else if (dynamic_cast<CallExpressionNode*>(n)) {
            reject(n, "indirect call");
        } else if (dynamic_cast<DestructuringAssignmentNode*>(n)) {
            if (!active || !statements.count(n)) reject(n, "nested destructuring assignment");
        } else if (auto* post = dynamic_cast<PostfixExpressionNode*>(n)) {
            if (!active || !statements.count(n)) rejectStore(n, post->expression.get(), "nested update");
        }
        auto check = [&](const std::string& op) {
            if (op == "&mut" && (!arguments.count(n) || !mutableArgument(n)))
                reject(n, "untracked mutable borrow");
            if (op == "++" || op == "--") reject(n, "prefix update");
        };
        if (auto* u = dynamic_cast<UnaryExpressionNode*>(n)) check(u->op);
        if (auto* u = dynamic_cast<PrefixExpressionNode*>(n)) check(u->op);
        return true;
    });
    for (auto* arg : arguments) {
        auto* name = mutableArgument(arg);
        if (name && (shadowed.count(*name) || (!locals.count(*name) && !objects.count(*name) && !parameters.count(*name))))
            reject(arg, "unresolved storage", name);
    }
}

void analyze(FunctionDeclarationNode& function, Summaries& summaries, const Bindings& targets, bool recursive) {
    for (size_t i = 0; i < function.parameters.size(); ++i) {
        auto* p = dynamic_cast<ParameterNode*>(function.parameters[i].get());
        auto* borrow = p ? dynamic_cast<BorrowType*>(p->type.get()) : nullptr;
        if (!borrow || !borrow->isMutableBorrow) continue;
        auto& s = summaries[{&function, i}];
        s.declaration = &function;
        s.argument = i;
        if (!function.body || function.isExternal || function.isIntrinsic || function.isUnsafe ||
            function.isAsync || function.isSpecification || !integer(borrow->baseType.get())) {
            s.reject(function.line, "unsupported-signature");
            continue;
        }
        if (recursive) s.reject(function.line, "recursive");
        std::set<ASTNode*> forwarded;
        std::set<std::string> names;
        for (auto& param : function.parameters) {
            auto* q = dynamic_cast<ParameterNode*>(param.get());
            if (!q || (q != p && !integer(q->type.get())) || !names.insert(q->name).second)
                s.reject(function.line, "unsupported-parameter");
        }
        ast_walk::walk(function.body.get(), nullptr, [&](ASTNode* n, auto*) {
            int line = n->line > 0 ? n->line : function.line;
            auto store = [&](ASTNode* target) {
                auto* id = dynamic_cast<IdentifierNode*>(target);
                if (!id || !names.count(id->value)) s.reject(line, "indirect-store");
                else if (id->value == p->name) s.write = line;
            };
            if (forwarded.count(n)) return false;
            if (auto* call = dynamic_cast<FunctionCallNode*>(n)) {
                auto binding = targets.find(call);
                if (binding == targets.end() || dynamic_cast<PipelineCallNode*>(n)) {
                    s.reject(line, "unresolved-call");
                    return true;
                }
                auto* target = binding->second;
                for (size_t j = 0; j < call->arguments.size(); ++j) {
                    auto* arg = call->arguments[j].get();
                    auto* formal = dynamic_cast<ParameterNode*>(target->parameters[j].get());
                    if (formal && integer(formal->type.get())) continue;
                    const auto* name = mutableArgument(arg);
                    auto found = summaries.find({target, j});
                    if (!name || !names.count(*name) || found == summaries.end()) {
                        s.reject(line, "unknown-binding");
                        continue;
                    }
                    forwarded.insert(arg);
                    const auto& child = found->second;
                    if (child.escape) s.escape = child.escape;
                    if (!child.reason.empty()) s.reject(child.unsupported, child.reason);
                    if (*name == p->name) {
                        if (child.write) s.write = child.write;
                        if (child.read) s.read = child.read;
                    }
                }
            } else if (auto* d = dynamic_cast<VariableDeclarationNode*>(n)) {
                if (!names.insert(d->name).second) s.reject(line, "shadow");
                if (!integer(d->type.get())) s.reject(line, "unsupported-local");
            } else if (auto* a = dynamic_cast<AssignmentExpressionNode*>(n)) {
                store(a->left.get());
            } else if (auto* post = dynamic_cast<PostfixExpressionNode*>(n)) {
                if (post->op == "++" || post->op == "--") store(post->expression.get());
                else s.reject(line, "postfix");
            } else if (auto* id = dynamic_cast<IdentifierNode*>(n)) {
                if (id->value == p->name) s.read = line;
                else if (!names.count(id->value)) s.reject(line, "nonlocal");
            } else if (auto* pre = dynamic_cast<PrefixExpressionNode*>(n)) {
                if (pre->op == "++" || pre->op == "--") store(pre->expression.get());
                else {
                    s.escape = line;
                    s.reject(line, "prefix");
                }
            } else if (auto* u = dynamic_cast<UnaryExpressionNode*>(n)) {
                if (u->op == "++" || u->op == "--") store(u->expression.get());
                else if (u->op != "-" && u->op != "+" && u->op != "!" && u->op != "~") {
                    s.escape = line;
                    s.reject(line, "unary");
                }
            } else if (!dynamic_cast<BlockNode*>(n) && !dynamic_cast<IfStatementNode*>(n) &&
                       !dynamic_cast<ReturnStatementNode*>(n) && !dynamic_cast<ValueNode*>(n) &&
                       !dynamic_cast<BinaryExpressionNode*>(n)) {
                s.reject(line, "unsupported-node");
            }
            return true;
        });
    }
}
}
