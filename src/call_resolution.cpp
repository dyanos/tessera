#include "call_resolution.h"
#include "FunctionCallNode.h"
#include "FunctionDeclarationNode.h"
#include "ParameterNode.h"
#include "checker_rules.h"
#include "interfaces.h"
#include "symbol_table.h"
#include "type_utils.h"

namespace call_resolution {
Types parameterHints(SymbolTable& table, const Symbol* symbol, size_t arity) {
    if (!symbol || !arity) return {};
    const auto* signature = dynamic_cast<const FunctionType*>(symbol->type.get());
    if (!signature) return {};
    Types hints;
    auto consider = [&](const FunctionType& candidate) {
        if (candidate.parameterTypes.size() != arity) return;
        if (hints.empty()) {
            for (const auto& parameter : candidate.parameterTypes) {
                hints.push_back(parameter ? parameter->clone() : nullptr);
            }
            return;
        }
        for (size_t i = 0; i < arity; ++i) {
            const auto& parameter = candidate.parameterTypes[i];
            if (hints[i] && (!parameter || parameter->getName() != hints[i]->getName() ||
                             !parameter->equals(*hints[i]))) hints[i].reset();
        }
    };
    consider(*signature);
    if (dynamic_cast<const FunctionSymbol*>(symbol)) {
        for (const auto* overload : table.functionOverloads(symbol->name)) {
            if (overload == symbol) continue;
            if (auto* other = dynamic_cast<const FunctionType*>(overload->type.get())) consider(*other);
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
