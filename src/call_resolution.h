#pragma once

#include "call_builtins.h"
#include "type.h"
#include <optional>

class ASTNode;
class FunctionCallNode;
class SymbolTable;
struct Symbol;
struct TemplateSymbol;

namespace call_resolution {
using Types = std::vector<std::unique_ptr<Type>>;

struct Resolution {
    explicit Resolution(const std::string& name) : builtin(call_resolution::builtin(name)) {}

    const Builtin& builtin;
    std::shared_ptr<const FunctionType> signature;
    Types templateArguments;
    bool shaped = false;
    bool builtinCandidate = false;
    std::optional<size_t> extentAxis;
};

bool contextualIntegerOperator(const std::string& op);
Types parameterHints(SymbolTable& table, const Symbol* symbol, const std::vector<std::unique_ptr<ASTNode>>& arguments);
Types argumentTypes(const std::vector<std::unique_ptr<ASTNode>>& arguments);
Types templateArguments(const FunctionCallNode& call, const TemplateSymbol& symbol, const Types& arguments);
std::unique_ptr<Type> templateResult(const TemplateSymbol& symbol, const Types& arguments);
enum class Conversions { Implicit, Contextual };
int conversionCost(const std::unique_ptr<Type>& parameter, const std::unique_ptr<Type>& argument, Conversions mode);
}
