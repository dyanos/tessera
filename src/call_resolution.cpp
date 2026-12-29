#include "call_resolution.h"
#include "ArrayLiteralNode.h"
#include "BinaryExpressionNode.h"
#include "FunctionCallNode.h"
#include "FunctionDeclarationNode.h"
#include "IdentifierNode.h"
#include "IfStatementNode.h"
#include "ParameterNode.h"
#include "UnaryExpressionNode.h"
#include "ValueNode.h"
#include "checker_rules.h"
#include "interfaces.h"
#include "symbol_table.h"
#include "type_utils.h"
#include <set>

namespace call_resolution {
bool contextualIntegerOperator(const std::string& op) {
    static const std::set<std::string> ops = {
        "+", "-", "*", "/", "%", "div", "mod", "&", "|", "^", "xor", "<<", ">>"
    };
    return ops.count(op) != 0;
}

namespace {
struct ArgumentHint {
    std::unique_ptr<Type> type;
    bool integerLiteral = false;
    bool arrayLiteral = false;

    bool accepts(const std::unique_ptr<Type>& parameter) const {
        if (!parameter) return true;
        if (arrayLiteral) return checker_rules::isArrayVectorType(parameter) || isInterfaceType(parameter.get());
        if (!type || (integerLiteral && fixedIntegerWidth(parameter->getName()))) return true;
        return conversionCost(parameter, type, Conversions::Contextual) >= 0;
    }
};

ArgumentHint inspectArgument(SymbolTable& table, const ASTNode* node) {
    if (!node) return {};
    if (const auto* unary = dynamic_cast<const UnaryExpressionNode*>(node)) {
        if (unary->op == "-" || unary->op == "+" || unary->op == "~") node = unary->expression.get();
        if (!node) return {};
    }
    if (const auto* literal = dynamic_cast<const ValueNode*>(node)) {
        auto type = ValueNode(*literal).getType();
        const bool integer = type && (type->getName() == "Int" || type->getName() == "Long");
        return {std::move(type), integer};
    }
    if (const auto* binary = dynamic_cast<const BinaryExpressionNode*>(node)) {
        if (!contextualIntegerOperator(binary->op)) return {};
        auto left = inspectArgument(table, binary->left.get());
        if (!left.integerLiteral || !inspectArgument(table, binary->right.get()).integerLiteral) return {};
        return left;
    }
    if (const auto* branch = dynamic_cast<const IfStatementNode*>(node)) {
        if (!branch->thenBlock || branch->thenBlock->statements.empty() ||
            !branch->elseBlock || branch->elseBlock->statements.empty()) return {};
        auto left = inspectArgument(table, branch->thenBlock->statements.back().get());
        if (!left.integerLiteral || !inspectArgument(table, branch->elseBlock->statements.back().get()).integerLiteral) return {};
        return left;
    }
    if (node->type) return {node->type->clone()};
    if (dynamic_cast<const ArrayLiteralNode*>(node)) return {nullptr, false, true};
    if (const auto* id = dynamic_cast<const IdentifierNode*>(node); id && id->value.find('.') == std::string::npos) {
        if (auto* binding = table.lookup(id->value); binding && binding->type) return {binding->type->clone()};
    }
    return {};
}
}

Types parameterHints(SymbolTable& table, const Symbol* symbol, const std::vector<std::unique_ptr<ASTNode>>& arguments) {
    const auto arity = arguments.size();
    if (!symbol || !arity) return {};
    const auto* signature = dynamic_cast<const FunctionType*>(symbol->type.get());
    if (!signature) return {};
    std::vector<const FunctionType*> candidates;
    if (signature->parameterTypes.size() == arity) candidates.push_back(signature);
    if (dynamic_cast<const FunctionSymbol*>(symbol)) {
        for (const auto* overload : table.functionOverloads(symbol->name)) {
            if (overload == symbol) continue;
            const auto* other = dynamic_cast<const FunctionType*>(overload->type.get());
            if (other && other->parameterTypes.size() == arity) candidates.push_back(other);
        }
    }
    if (candidates.size() > 1) {
        std::vector<ArgumentHint> known;
        known.reserve(arity);
        for (const auto& argument : arguments) known.push_back(inspectArgument(table, argument.get()));
        std::vector<const FunctionType*> viable;
        for (const auto* candidate : candidates) {
            size_t i = 0;
            while (i < arity && known[i].accepts(candidate->parameterTypes[i])) ++i;
            if (i == arity) viable.push_back(candidate);
        }
        if (!viable.empty()) candidates = std::move(viable);
    }
    Types hints;
    for (const auto* candidate : candidates) {
        if (hints.empty()) {
            for (const auto& parameter : candidate->parameterTypes) {
                hints.push_back(parameter ? parameter->clone() : nullptr);
            }
            continue;
        }
        for (size_t i = 0; i < arity; ++i) {
            const auto& parameter = candidate->parameterTypes[i];
            if (hints[i] && (!parameter || parameter->getName() != hints[i]->getName() ||
                             !parameter->equals(*hints[i]))) hints[i].reset();
        }
    }
    return hints;
}

Types argumentTypes(const std::vector<std::unique_ptr<ASTNode>>& arguments) {
    Types types;
    types.reserve(arguments.size());
    for (const auto& argument : arguments) {
        auto type = argument ? argument->getType() : nullptr;
        types.push_back(type ? std::move(type) : std::make_unique<UnknownType>());
    }
    return types;
}

Types templateArguments(const FunctionCallNode& call, const TemplateSymbol& symbol, const Types& arguments) {
    const auto* declaration = dynamic_cast<const FunctionDeclarationNode*>(symbol.declaration.get());
    Types result(symbol.templateParams.empty() ? symbol.typeParameters.size() : symbol.templateParams.size());
    for (size_t i = 0; i < call.explicitTypeArgs.size() && i < result.size(); ++i) {
        if (call.explicitTypeArgs[i]) result[i] = call.explicitTypeArgs[i]->clone();
    }
    if (!declaration) return result;
    for (size_t p = 0; p < declaration->parameters.size() && p < arguments.size(); ++p) {
        const auto* parameter = dynamic_cast<const ParameterNode*>(declaration->parameters[p].get());
        if (!parameter || !parameter->type || !arguments[p]) continue;
        for (size_t t = 0; t < result.size(); ++t) {
            if (result[t]) continue;
            const auto& name = symbol.templateParams.empty() ? symbol.typeParameters[t] : symbol.templateParams[t].name;
            if (parameter->type->getName() == name) result[t] = arguments[p]->clone();
        }
    }
    return result;
}

std::unique_ptr<Type> templateResult(const TemplateSymbol& symbol, const Types& arguments) {
    const auto* declaration = dynamic_cast<const FunctionDeclarationNode*>(symbol.declaration.get());
    if (!declaration || !declaration->returnType) return std::make_unique<UnknownType>();
    for (size_t i = 0; i < symbol.typeParameters.size(); ++i) {
        if (declaration->returnType->getName() == symbol.typeParameters[i]) {
            if (i < arguments.size() && arguments[i]) return arguments[i]->clone();
            return std::make_unique<UnknownType>();
        }
    }
    return declaration->returnType->clone();
}

int conversionCost(const std::unique_ptr<Type>& parameter, const std::unique_ptr<Type>& argument, Conversions mode) {
    using namespace checker_rules;
    if (!parameter || !argument) return -1;
    if (parameter->getName() == argument->getName()) return 0;
    if (mode == Conversions::Contextual && parameter->isBasicType() && parameter->equals(*argument)) return 1;
    if (const int widen = numericWideningCost(*argument, *parameter)) return widen;
    if (argument->equals(parameter) || argument->isSubtypeOf(parameter)) return 3;
    if (mode == Conversions::Implicit) return -1;
    if (isAssignableType(parameter.get(), argument.get()) || isArrayVectorAlias(parameter, argument)) return 4;
    if ((parameter->getName() == "Char" || parameter->getName() == "Nat") && isIntegerTypeName(argument)) return 3;
    if (const auto* borrow = dynamic_cast<const BorrowType*>(parameter.get())) {
        auto base = stripBorrow(argument);
        if (isAssignableType(borrow->baseType.get(), base.get())) return 3;
    }
    return isInterfaceType(parameter.get()) ? 5 : -1;
}
}
