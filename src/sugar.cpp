#include "compiler_session.h"
#include "sugar.h"
#include "type_checker.h"

#include "parser.h"
#include "lexer.h"
#include "all_ast.h"
#include "enum_nodes.h"
#include "ast_walk.h"

#include <iostream>
#include <map>
#include <set>
#include <string>

struct tessera::SugarState {
    std::set<std::string> moveOnlyStructs;
    std::map<std::string, std::set<std::string>> boundParentFields;
};

namespace {
tessera::SugarState& state() { return tessera::currentSession().sugar.get(); }

std::string freshName(const std::string& prefix) {
    return "__" + prefix + "_" + std::to_string(tessera::currentSession().names.sugar++);
}

bool isOrdering(const std::string& op) {
    return op == "<" || op == "<=" || op == ">" || op == ">=";
}

bool isPure(ASTNode* node) {
    if (dynamic_cast<IdentifierNode*>(node) || dynamic_cast<ValueNode*>(node)) return true;
    if (auto* access = dynamic_cast<AccessFieldNode*>(node)) return isPure(access->base.get());
    if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) return unary->op == "-" && isPure(unary->expression.get());
    return false;
}

bool isPatternTest(ASTNode* node) {
    auto* test = dynamic_cast<MatchExpressionNode*>(node);
    return test && test->isTest;
}

bool isConjunction(ASTNode* node) {
    auto* binary = dynamic_cast<BinaryExpressionNode*>(node);
    return binary && (binary->op == "and" || binary->op == "&&");
}

void collectConjuncts(std::unique_ptr<ASTNode> node, std::vector<std::unique_ptr<ASTNode>>& out) {
    if (isConjunction(node.get())) {
        auto* binary = static_cast<BinaryExpressionNode*>(node.get());
        collectConjuncts(std::move(binary->left), out);
        collectConjuncts(std::move(binary->right), out);
        return;
    }
    out.push_back(std::move(node));
}

std::unique_ptr<ASTNode> conjunction(std::vector<std::unique_ptr<ASTNode>>& items, size_t from, size_t to) {
    std::unique_ptr<ASTNode> result;
    for (size_t i = from; i < to; ++i) {
        if (!result) result = std::move(items[i]);
        else result = std::make_unique<BinaryExpressionNode>(std::move(result), "and", std::move(items[i]));
    }
    return result;
}

std::unique_ptr<BlockNode> blockOf(std::unique_ptr<ASTNode> node) {
    if (auto* block = dynamic_cast<BlockNode*>(node.get())) {
        node.release();
        return std::unique_ptr<BlockNode>(block);
    }
    auto block = std::make_unique<BlockNode>();
    block->statements.push_back(std::move(node));
    return block;
}

std::unique_ptr<BlockNode> cloneBlock(const std::unique_ptr<BlockNode>& block) {
    return block ? std::make_unique<BlockNode>(*block) : std::make_unique<BlockNode>();
}

std::unique_ptr<ASTNode> lowerConjuncts(std::vector<std::unique_ptr<ASTNode>>& items, size_t from,
                                        std::unique_ptr<BlockNode> thenBlock,
                                        const std::unique_ptr<BlockNode>& elseBlock, int line) {
    size_t k = from;
    while (k < items.size() && !isPatternTest(items[k].get())) ++k;
    if (k == items.size()) {
        if (from == items.size()) return thenBlock;
        auto plain = std::make_unique<IfStatementNode>(conjunction(items, from, k), std::move(thenBlock),
                                                       elseBlock ? cloneBlock(elseBlock) : nullptr);
        plain->line = line;
        return plain;
    }
    if (k > from) {
        auto inner = lowerConjuncts(items, k, std::move(thenBlock), elseBlock, line);
        auto guarded = std::make_unique<IfStatementNode>(conjunction(items, from, k), blockOf(std::move(inner)),
                                                         elseBlock ? cloneBlock(elseBlock) : nullptr);
        guarded->line = line;
        return guarded;
    }
    std::unique_ptr<MatchExpressionNode> test(static_cast<MatchExpressionNode*>(items[k].release()));
    bool morePatterns = false;
    for (size_t i = k + 1; i < items.size(); ++i) morePatterns = morePatterns || isPatternTest(items[i].get());

    auto lowered = std::make_unique<MatchExpressionNode>();
    lowered->line = line;
    lowered->lenientArms = true;
    lowered->expression = std::move(test->expression);
    std::unique_ptr<ASTNode> guard;
    std::unique_ptr<ASTNode> arm;
    if (morePatterns) {
        arm = blockOf(lowerConjuncts(items, k + 1, std::move(thenBlock), elseBlock, line));
    }
    else {
        guard = conjunction(items, k + 1, items.size());
        arm = std::move(thenBlock);
    }
    lowered->cases.emplace_back(std::move(test->cases[0].first), std::move(arm));
    lowered->cases.emplace_back(std::make_unique<UnitNode>(), cloneBlock(elseBlock));
    lowered->normalizeCaseData();
    lowered->guards[0] = std::move(guard);
    if (!test->alternatives.empty()) lowered->alternatives[0] = std::move(test->alternatives[0]);
    return lowered;
}

bool diverges(ASTNode* node) {
    if (!node) return false;
    if (dynamic_cast<ReturnStatementNode*>(node) || dynamic_cast<LoopControlNode*>(node)) return true;
    if (auto* block = dynamic_cast<BlockNode*>(node)) {
        return !block->statements.empty() && diverges(block->statements.back().get());
    }
    if (auto* branch = dynamic_cast<IfStatementNode*>(node)) {
        return branch->elseBlock && diverges(branch->thenBlock.get()) && diverges(branch->elseBlock.get());
    }
    if (auto* lowered = dynamic_cast<MatchExpressionNode*>(node); lowered && lowered->lenientArms) {
        for (auto& c : lowered->cases) {
            if (!diverges(c.second.get())) return false;
        }
        return !lowered->cases.empty();
    }
    return false;
}

std::string capturedAssignment(LambdaExpressionNode& lambda) {
    std::set<std::string> declared;
    for (auto& argument : lambda.arguments) {
        if (auto* parameter = dynamic_cast<ParameterNode*>(argument.get())) declared.insert(parameter->name);
    }
    std::string found;
    auto assigned = [&](ASTNode* target) {
        auto* id = dynamic_cast<IdentifierNode*>(target);
        if (!id || id->value.find('.') != std::string::npos || declared.count(id->value)) return;
        if (found.empty()) found = id->value;
    };
    auto visit = [&](auto&& self, ASTNode* node) -> void {
        if (!node || !found.empty()) return;
        auto* inner = dynamic_cast<LambdaExpressionNode*>(node);
        const bool scoped = inner || dynamic_cast<BlockNode*>(node);
        std::set<std::string> outer;
        if (scoped) outer = declared;
        if (inner) {
            for (auto& argument : inner->arguments) {
                if (auto* parameter = dynamic_cast<ParameterNode*>(argument.get())) declared.insert(parameter->name);
            }
        }
        else if (auto* assignment = dynamic_cast<AssignmentExpressionNode*>(node)) {
            if (!assignment->isNamedArgument) assigned(assignment->left.get());
        }
        else if (auto* postfix = dynamic_cast<PostfixExpressionNode*>(node)) assigned(postfix->expression.get());
        else if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) {
            if (prefix->op == "++" || prefix->op == "--") assigned(prefix->expression.get());
        }
        ast_walk::forEachChild(node, [&](ASTNode* child, std::unique_ptr<ASTNode>*) { self(self, child); });
        if (auto* declaration = dynamic_cast<VariableDeclarationNode*>(node)) declared.insert(declaration->name);
        if (scoped) declared.swap(outer);
    };
    visit(visit, lambda.body.get());
    return found;
}

const char* kFormatPrelude = R"TESSERA(
external def csec_format_i64(value: Long, spec: String): String;
external def csec_format_float(value: Float, spec: String): String;
external def csec_format_double(value: Double, spec: String): String;
external def csec_format_string(value: String, spec: String): String;
def __fmt(value: Int, spec: String): String = csec_format_i64(value, spec)
def __fmt(value: Long, spec: String): String = csec_format_i64(value, spec)
def __fmt(value: Double, spec: String): String = csec_format_double(value, spec)
def __fmt(value: Float, spec: String): String = csec_format_float(value, spec)
def __fmt(value: String, spec: String): String = csec_format_string(value, spec)
def __fmt(value: Bool, spec: String): String = csec_format_string("" + value, spec)
def __fmt(value: Char, spec: String): String = csec_format_string("" + value, spec)
)TESSERA";

bool mentionsCall(ASTNode* program, const std::string& name, bool method) {
    bool found = false;
    ast_walk::walk(program, nullptr, [&](ASTNode* node, std::unique_ptr<ASTNode>*) {
        if (found) return false;
        if (!method) {
            if (auto* call = dynamic_cast<FunctionCallNode*>(node); call && call->functionName == name) found = true;
        }
        else if (auto* call = dynamic_cast<MethodCallNode*>(node); call && call->methodName == name) found = true;
        return !found;
    });
    return found;
}

void addFormatPrelude(ProgramNode& program) {
    Lexer lexer(kFormatPrelude);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto prelude = parser.parse();
    auto* preludeProgram = dynamic_cast<ProgramNode*>(prelude.get());
    if (!preludeProgram) return;
    std::vector<std::unique_ptr<ASTNode>> statements;
    for (auto& statement : preludeProgram->statements) {
        ast_walk::walk(statement.get(), nullptr, [](ASTNode* n, std::unique_ptr<ASTNode>*) { n->line = 0; return true; });
        statements.push_back(std::move(statement));
    }
    for (auto& statement : program.statements) statements.push_back(std::move(statement));
    program.statements = std::move(statements);
}


void classifyStructs(ProgramNode& program) {
    state().moveOnlyStructs.clear();
    std::set<std::string> classes;
    std::vector<ClassDeclarationNode*> structs;
    for (auto& raw : program.statements) {
        if (auto* decl = dynamic_cast<ClassDeclarationNode*>(raw.get())) {
            if (decl->isStruct) structs.push_back(decl);
            else classes.insert(decl->name);
        }
    }
    auto owned = [&](const Type* type) {
        if (!type) return false;
        if (type->getKind() == Type::Kind::CLASS)
            return classes.count(type->getName()) != 0 || state().moveOnlyStructs.count(type->getName()) != 0;
        return !typeIsCopy(type);
    };
    size_t before;
    do {
        before = state().moveOnlyStructs.size();
        for (auto* decl : structs) {
            if (state().moveOnlyStructs.count(decl->name)) continue;
            for (auto& param : decl->constructorParams) {
                if (owned(static_cast<ParameterNode&>(*param).type.get())) state().moveOnlyStructs.insert(decl->name);
            }
            if (auto* body = dynamic_cast<ClassBodyNode*>(decl->body.get())) {
                for (auto& raw : body->fields) {
                    auto& field = static_cast<VariableDeclarationNode&>(*raw);
                    if (owned(field.type.get())) state().moveOnlyStructs.insert(decl->name);
                }
            }
        }
    } while (before != state().moveOnlyStructs.size());
}

void addCopyMethod(ClassDeclarationNode& structNode) {
    auto* body = dynamic_cast<ClassBodyNode*>(structNode.body.get());
    if (!body) {
        structNode.body = std::make_unique<ClassBodyNode>();
        body = static_cast<ClassBodyNode*>(structNode.body.get());
    }
    for (auto& method : body->methods) {
        if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(method.get()); fn && fn->name == "copy") return;
    }
    auto copy = std::make_unique<FunctionDeclarationNode>();
    copy->name = "copy";
    copy->line = structNode.line;
    copy->returnType = std::make_unique<ClassType>(structNode.name);
    std::vector<std::unique_ptr<ASTNode>> arguments;
    for (auto& raw : structNode.constructorParams) {
        auto* field = dynamic_cast<ParameterNode*>(raw.get());
        if (!field || !field->type) return;
        auto parameter = std::make_unique<ParameterNode>(field->name, field->type->clone());
        parameter->line = structNode.line;
        parameter->defaultValue = std::make_unique<AccessFieldNode>(std::make_unique<IdentifierNode>("this"),
                                                                    std::make_unique<IdentifierNode>(field->name));
        copy->parameters.push_back(std::move(parameter));
        arguments.push_back(std::make_unique<IdentifierNode>(field->name));
    }
    auto result = std::make_unique<ReturnStatementNode>();
    result->expression = std::make_unique<ClassInstanceCreationNode>(structNode.name, std::move(arguments));
    copy->body = std::make_unique<BlockNode>();
    copy->body->statements.push_back(std::move(result));
    body->methods.push_back(std::move(copy));
}


class StructInheritance {
    std::map<std::string, ClassDeclarationNode*> declarations;
    std::set<std::string> visiting;
    std::set<std::string> enums;

    bool expand(ClassDeclarationNode& child) {
        if (child.superClassName.empty()) return true;
        auto fail = [&](const std::string& message) {
            std::cerr << "Type error: " << child.name << " extends " << child.superClassName
                      << ": " << message << std::endl;
            return false;
        };
        auto found = declarations.find(child.superClassName);
        if (!child.isStruct) {
            if (found != declarations.end() && found->second->isStruct) return fail("a class cannot extend a struct");
            return true;
        }
        if (found == declarations.end() || !found->second->isStruct)
            return fail("expected a parent struct");
        auto& parent = *found->second;
        if (!parent.body || !child.body) return fail("external struct inheritance is unsupported");
        if (!visiting.insert(child.name).second) return fail("cyclic struct inheritance");
        if (!expand(parent)) return false;
        visiting.erase(child.name);
        auto& bound = state().boundParentFields[child.name];
        bound = state().boundParentFields[parent.name];

        auto& body = static_cast<ClassBodyNode&>(*child.body);
        auto& inherited = static_cast<ClassBodyNode&>(*parent.body);
        std::map<std::string, ParameterNode*> params;
        std::set<std::string> fields;
        for (auto& raw : child.constructorParams) {
            auto& param = static_cast<ParameterNode&>(*raw);
            params[param.name] = &param;
            fields.insert(param.name);
        }
        for (auto& raw : body.fields) fields.insert(static_cast<VariableDeclarationNode&>(*raw).name);
        std::map<std::string, ASTNode*> args;
        if (child.parentArguments) {
            for (auto& raw : static_cast<BlockNode&>(*child.parentArguments).statements) {
                auto* arg = dynamic_cast<AssignmentExpressionNode*>(raw.get());
                if (!arg || !arg->isNamedArgument) return fail("expected a named parent argument");
                auto name = static_cast<IdentifierNode&>(*arg->left).value;
                if (!args.emplace(name, arg->right.get()).second) return fail("duplicate argument " + name);
            }
        }

        std::vector<std::unique_ptr<ASTNode>> merged;
        for (auto& raw : parent.constructorParams) {
            auto& param = static_cast<ParameterNode&>(*raw);
            auto it = args.find(param.name);
            ASTNode* value = param.defaultValue.get();
            if (it != args.end()) {
                value = it->second;
                args.erase(it);
            }
            auto* id = dynamic_cast<IdentifierNode*>(value);
            auto source = params.end();
            if (!child.parentArguments) source = params.find(param.name);
            else if (id && value != param.defaultValue.get()) source = params.find(id->value);
            if (source != params.end()) {
                if (!param.type->equals(source->second->type)) return fail("type mismatch for " + param.name);
                if (source->first == param.name) continue;
            }
            if (!value) return fail("missing argument " + param.name);
            if (fields.count(param.name)) return fail("cannot shadow field " + param.name);
            if (value != param.defaultValue.get() && source == params.end()) {
                auto* access = dynamic_cast<AccessFieldNode*>(value);
                auto* base = access ? dynamic_cast<IdentifierNode*>(access->base.get()) : nullptr;
                auto* unary = dynamic_cast<UnaryExpressionNode*>(value);
                if (!dynamic_cast<ValueNode*>(value) &&
                    !(unary && unary->op == "-" && dynamic_cast<ValueNode*>(unary->expression.get())) &&
                    !(base && enums.count(base->value)) &&
                    !(id && enums.count(id->value.substr(0, id->value.find('.')))))
                    return fail("expected a literal, enum variant or constructor parameter for " + param.name);
            }
            auto field = std::make_unique<VariableDeclarationNode>(param.name, param.type->clone(), value->clone(), false, true);
            field->hasExplicitType = true;
            bound.insert(param.name);
            merged.push_back(std::move(field));
        }
        if (!args.empty()) return fail("unknown argument " + args.begin()->first);
        for (auto& raw : inherited.fields) {
            auto& field = static_cast<VariableDeclarationNode&>(*raw);
            if (fields.count(field.name)) return fail("cannot shadow field " + field.name);
            merged.push_back(raw->clone());
        }
        for (auto& raw : body.fields) merged.push_back(std::move(raw));
        body.fields = std::move(merged);
        std::set<std::string> methods;
        for (auto& raw : body.methods) methods.insert(static_cast<FunctionDeclarationNode&>(*raw).name);
        for (auto& raw : inherited.methods) {
            auto& method = static_cast<FunctionDeclarationNode&>(*raw);
            if (methods.count(method.name)) return fail("cannot override method " + method.name);
            body.methods.push_back(raw->clone());
        }
        child.superClassName.clear();
        child.parentArguments.reset();
        return true;
    }

public:
    bool run(ProgramNode& program) {
        for (auto& statement : program.statements) {
            if (auto* cls = dynamic_cast<ClassDeclarationNode*>(statement.get())) declarations[cls->name] = cls;
            if (auto* e = dynamic_cast<EnumDeclarationNode*>(statement.get())) enums.insert(e->name);
        }
        for (auto& entry : declarations) if (!expand(*entry.second)) return false;
        return true;
    }
};

}  // namespace

bool conditionHasPatternTest(ASTNode* condition) {
    if (isPatternTest(condition)) return true;
    if (!isConjunction(condition)) return false;
    auto* binary = static_cast<BinaryExpressionNode*>(condition);
    return conditionHasPatternTest(binary->left.get()) || conditionHasPatternTest(binary->right.get());
}

std::unique_ptr<ASTNode> lowerPatternIf(std::unique_ptr<IfStatementNode> node) {
    std::vector<std::unique_ptr<ASTNode>> items;
    collectConjuncts(std::move(node->condition), items);
    return lowerConjuncts(items, 0, std::move(node->thenBlock), node->elseBlock, node->line);
}

void nestLetElse(std::vector<std::unique_ptr<ASTNode>>& statements) {
    for (size_t i = statements.size(); i-- > 0;) {
        auto* binding = dynamic_cast<MatchExpressionNode*>(statements[i].get());
        if (!binding || !binding->letElse || binding->cases.empty() || binding->cases[0].second) continue;
        auto rest = std::make_unique<BlockNode>();
        for (size_t k = i + 1; k < statements.size(); ++k) rest->statements.push_back(std::move(statements[k]));
        statements.resize(i + 1);
        binding->cases[0].second = std::move(rest);
    }
}

bool isBoundParentField(const std::string& owner, const std::string& field) {
    auto it = state().boundParentFields.find(owner);
    return it != state().boundParentFields.end() && it->second.count(field);
}

bool isMoveOnlyStruct(const std::string& name) { return state().moveOnlyStructs.count(name) != 0; }

bool lowerSugar(ASTNode* root) {
    state().boundParentFields.clear();
    auto* program = dynamic_cast<ProgramNode*>(root);
    if (!program) return true;
    if (!StructInheritance().run(*program)) return false;
    classifyStructs(*program);
    if (mentionsCall(program, "copy", true)) {
        for (auto& statement : program->statements) {
            auto* structNode = dynamic_cast<ClassDeclarationNode*>(statement.get());
            if (structNode && structNode->isStruct && !structNode->isExternal &&
                (!structNode->constructorParams.empty() || state().boundParentFields.count(structNode->name))) {
                if (!isMoveOnlyStruct(structNode->name)) addCopyMethod(*structNode);
            }
        }
    }
    if (mentionsCall(program, "__fmt", false)) addFormatPrelude(*program);
    return true;
}

std::unique_ptr<ASTNode> Parser::parseCoalesceExpression() {
    auto left = parsePipelineExpression();
    if (!match(TokenType::OPERATOR, "??")) return left;
    const int line = previous().line;
    auto right = requireOperand(parseCoalesceExpression(), "??");
    auto node = std::make_unique<MatchExpressionNode>();
    node->line = line;
    node->coalesce = true;
    node->expression = std::move(left);
    node->cases.emplace_back(nullptr, nullptr);
    node->cases.emplace_back(std::make_unique<UnitNode>(), std::move(right));
    node->normalizeCaseData();
    return node;
}

std::unique_ptr<ASTNode> Parser::parseComparisonChain(std::vector<std::unique_ptr<ASTNode>> operands,
                                                      const std::vector<std::string>& ops) {
    const bool ascending = ops[0] == "<" || ops[0] == "<=";
    for (const auto& op : ops) {
        if ((op == "<" || op == "<=") != ascending) {
            error("a comparison chain must not mix '<'/'<=' with '>'/'>='");
            return nullptr;
        }
    }
    const size_t n = operands.size();
    std::vector<std::string> names(n);
    if (specificationParseDepth == 0) {
        for (size_t i = 1; i + 1 < n; ++i) {
            if (!isPure(operands[i].get())) names[i] = freshName("cmp");
        }
        if (!names[1].empty() && !dynamic_cast<ValueNode*>(operands[0].get())) names[0] = freshName("cmp");
    }
    auto bind = [&](BlockNode& block, size_t i) {
        auto type = operands[i]->getType();
        block.statements.push_back(std::make_unique<VariableDeclarationNode>(
            names[i], type ? std::move(type) : std::make_unique<UnknownType>(), std::move(operands[i]), false));
    };
    auto use = [&](size_t i, bool again) -> std::unique_ptr<ASTNode> {
        if (!names[i].empty()) return std::make_unique<IdentifierNode>(names[i]);
        return again ? operands[i]->clone() : std::move(operands[i]);
    };
    std::unique_ptr<ASTNode> chain;
    for (size_t i = n - 1; i > 0; --i) {
        auto comparison = std::make_unique<BinaryExpressionNode>(use(i - 1, i > 1), ops[i - 1], use(i, false));
        if (chain) chain = std::make_unique<BinaryExpressionNode>(std::move(comparison), "and", std::move(chain));
        else chain = std::move(comparison);
        if (!names[i].empty()) {
            auto block = std::make_unique<BlockNode>();
            if (i == 1 && !names[0].empty()) bind(*block, 0);
            bind(*block, i);
            block->statements.push_back(std::move(chain));
            chain = std::move(block);
        }
    }
    return chain;
}

std::unique_ptr<ASTNode> Parser::parsePatternTest(std::unique_ptr<ASTNode> value) {
    auto test = std::make_unique<MatchExpressionNode>();
    test->line = previous().line;
    test->isTest = true;
    test->expression = std::move(value);
    auto pattern = parsePattern();
    if (!pattern) {
        error("Expected a pattern after 'is'");
        return nullptr;
    }
    std::vector<std::unique_ptr<ASTNode>> alternatives;
    while (match(TokenType::OPERATOR, "|")) alternatives.push_back(parsePattern());
    test->cases.emplace_back(std::move(pattern), std::make_unique<ValueNode>("true", TokenType::BOOLEAN_LITERAL));
    test->cases.emplace_back(std::make_unique<UnitNode>(), std::make_unique<ValueNode>("false", TokenType::BOOLEAN_LITERAL));
    test->normalizeCaseData();
    test->alternatives[0] = std::move(alternatives);
    return test;
}

bool Parser::looksLikeShortLambda() const {
    if (position >= tokens.size() || tokens[position].type != TokenType::OPERATOR || tokens[position].value != "(") return false;
    int depth = 0;
    for (size_t k = position; k < tokens.size(); ++k) {
        const Token& t = tokens[k];
        if (t.type == TokenType::END_OF_FILE) return false;
        if (t.type != TokenType::OPERATOR) continue;
        if (t.value == "(" || t.value == "[" || t.value == "{") ++depth;
        else if (t.value == ")" || t.value == "]" || t.value == "}") {
            if (--depth == 0) {
                return k + 1 < tokens.size() && tokens[k + 1].type == TokenType::OPERATOR && tokens[k + 1].value == "->";
            }
        }
    }
    return false;
}

std::unique_ptr<ASTNode> Parser::parseShortLambda() {
    auto lambda = std::make_unique<LambdaExpressionNode>();
    lambda->line = peek().line;
    lambda->capturesByReference = false;
    expect(TokenType::OPERATOR, "(");
    if (!check(TokenType::OPERATOR, ")")) {
        do {
            expect(TokenType::IDENTIFIER);
            auto parameter = std::make_unique<ParameterNode>();
            parameter->name = previous().value;
            parameter->type = match(TokenType::OPERATOR, ":") ? parseType() : std::make_unique<UnknownType>();
            lambda->arguments.push_back(std::move(parameter));
        } while (match(TokenType::OPERATOR, ","));
    }
    expect(TokenType::OPERATOR, ")");
    expect(TokenType::OPERATOR, "->");
    if (match(TokenType::OPERATOR, "{")) {
        lambda->body = parseBlock();
    }
    else {
        auto body = std::make_unique<BlockNode>();
        body->statements.push_back(parseExpression());
        lambda->body = std::move(body);
    }
    const std::string assigned = capturedAssignment(*lambda);
    if (!assigned.empty()) {
        error("a lambda written '(...) -> ...' captures by value, so assigning the captured variable '" + assigned +
              "' would change only its copy; write [&](...) -> { ... } to change the original");
        return nullptr;
    }
    return lambda;
}

bool Parser::looksLikeLetElse() const {
    if (position + 1 >= tokens.size() || tokens[position].type != TokenType::IDENTIFIER) return false;
    const Token& next = tokens[position + 1];
    if (next.type != TokenType::OPERATOR) return false;
    if (next.value == "(") return true;
    return next.value == "." && position + 2 < tokens.size() && tokens[position + 2].type == TokenType::IDENTIFIER;
}

std::unique_ptr<ASTNode> Parser::parseLetElse(bool isMutable) {
    if (isMutable) {
        error("a pattern binding 'var Pattern = value else { ... }' must use 'val'");
        return nullptr;
    }
    auto binding = std::make_unique<MatchExpressionNode>();
    binding->line = peek().line;
    binding->letElse = true;
    binding->lenientArms = true;
    auto pattern = parsePattern();
    expect(TokenType::OPERATOR, "=");
    binding->expression = parseExpression();
    if (!match(TokenType::KEYWORD, "else")) {
        error("Expected 'else { ... }' after a pattern binding 'val Pattern = value'");
        return nullptr;
    }
    expect(TokenType::OPERATOR, "{");
    auto otherwise = parseBlock();
    match(TokenType::OPERATOR, ";");
    if (!diverges(otherwise.get())) {
        error("the 'else' block of 'val Pattern = value else { ... }' must end with return, break or continue");
        return nullptr;
    }
    binding->cases.emplace_back(std::move(pattern), nullptr);
    binding->cases.emplace_back(std::make_unique<UnitNode>(), std::move(otherwise));
    binding->normalizeCaseData();
    return binding;
}

bool Parser::isOrderingOperatorToken() const {
    return position < tokens.size() && tokens[position].type == TokenType::OPERATOR && isOrdering(tokens[position].value);
}
