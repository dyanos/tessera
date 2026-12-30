// type_checker.cpp

#include "compiler_session.h"
#include "type_checker.h"
#include <optional>
#include "absolute_memory.h"
#include "codegen.h"
#include "symbol.h"
#include "type_utils.h"
#include "dict_support.h"
#include "tensor_shape.h"
#include "tensor_builtins.h"

#include <algorithm>
#include <charconv>
#include <iostream>
#include <llvm/Support/SaveAndRestore.h>
#include <set>

#include "all_ast.h"
#include "ctfe.h"
#include "dispatch.h"
#include "typed_rules.h"
#include "ast_walk.h"
#include "array_methods.h"
#include "enums.h"
#include "diagnostic_source.h"
#include "sugar.h"
#include "interfaces.h"
#include "default_arguments.h"
#include "checker_rules.h"
#include "ownership_flow.h"
#include <map>

namespace checker_rules {
bool isResolvedType(const std::unique_ptr<Type>& type) {
    return type && type->getKind() != Type::Kind::UNKNOWN;
}

bool isTensorLikeType(const std::unique_ptr<Type>& type) {
    if (!type) return false;
    const std::string name = type->getName();
    return name == "Tensor" || name.rfind("Tensor$", 0) == 0;
}

bool containsNamedAxes(const Type* type) {
    const auto any = [](const auto& entries) {
        return std::any_of(entries.begin(), entries.end(), [](const auto& entry) {
            return containsNamedAxes(entry.get());
        });
    };
    if (TensorShape::isSymbol(type)) return true;
    if (const auto* shaped = dynamic_cast<const GenericType*>(type)) return any(shaped->typeArguments);
    if (const auto* borrow = dynamic_cast<const BorrowType*>(type)) return containsNamedAxes(borrow->baseType.get());
    if (const auto* box = dynamic_cast<const BoxType*>(type)) return containsNamedAxes(box->baseType.get());
    if (const auto* pointer = dynamic_cast<const UnsafePointerType*>(type)) return containsNamedAxes(pointer->baseType.get());
    if (const auto* array = dynamic_cast<const ArrayType*>(type)) return containsNamedAxes(array->elementType.get());
    if (const auto* tuple = dynamic_cast<const TupleType*>(type)) return any(tuple->elementTypes);
    if (const auto* function = dynamic_cast<const FunctionType*>(type)) {
        return containsNamedAxes(function->returnType.get()) || any(function->parameterTypes);
    }
    return false;
}

bool isI64IntegerAlias(const std::unique_ptr<Type>& type) {
    if (!type) return false;
    const std::string name = type->getName();
    return name == "Long" || name == "Natural" || name == "Integer";
}

bool isIntegerTypeName(const std::unique_ptr<Type>& type) {
    if (!type) return false;
    const std::string name = type->getName();
    return name == "Byte" || name == "Short" || name == "Int" ||
           name == "Long" || name == "Natural" || name == "Integer";
}

std::unique_ptr<Type> collectionElementType(const std::unique_ptr<Type>& rawType) {
    // Auto-deref: iterating a borrowed collection (`&Vector[T]`) yields elements of T.
    auto* type = rawType.get();
    if (auto* borrow = dynamic_cast<BorrowType*>(type)) type = borrow->baseType.get();
    if (auto* arrType = dynamic_cast<ArrayType*>(type)) {
        return arrType->elementType ? arrType->elementType->clone() : std::make_unique<UnknownType>();
    }
    if (auto* genType = dynamic_cast<GenericType*>(type)) {
        const std::string base = genType->baseType ? genType->baseType->getName() : "";
        if ((base == "Array" || base == "Vector") && !genType->typeArguments.empty()) {
            return genType->typeArguments[0] ? genType->typeArguments[0]->clone() : std::make_unique<UnknownType>();
        }
    }
    return std::make_unique<UnknownType>();
}

// Vector and Array are interchangeable spellings of the same flat array type. A `new T[n]`
// value is typed Array, so a function declared to return Vector[T] (or the reverse) is not a
// type error as long as the element types agree.
bool isArrayVectorType(const std::unique_ptr<Type>& type) {
    if (!type) return false;
    if (type->getKind() == Type::Kind::ARRAY) return true;
    if (auto* genType = dynamic_cast<GenericType*>(type.get())) {
        const std::string base = genType->baseType ? genType->baseType->getName() : "";
        return base == "Array" || base == "Vector";
    }
    return false;
}

bool isArrayVectorAlias(const std::unique_ptr<Type>& a, const std::unique_ptr<Type>& b) {
    if (!isArrayVectorType(a) || !isArrayVectorType(b)) return false;
    auto elementA = collectionElementType(a);
    auto elementB = collectionElementType(b);
    if (!isResolvedType(elementA) || !isResolvedType(elementB)) return true;
    return elementA->equals(elementB) ||
        (isIntegerTypeName(elementA) && isIntegerTypeName(elementB));
}

FunctionSymbol* ensureFunctionSymbol(FunctionDeclarationNode& node) {
    auto& cg = tessera::currentSession().codegen();
    // One symbol per overload: look the function up by its exact parameter types.
    auto nodeType = node.getType();
    const auto& signature = dynamic_cast<const FunctionType&>(*nodeType);
    auto* existing = cg.symbolTable.lookupFunctionExact(node.name, signature.parameterTypes);
    if (existing) {
        return existing;
    }

    auto symbol = std::make_unique<FunctionSymbol>(node.name, std::move(nodeType), nullptr, false, SymbolType::FUNCTION);
    auto* raw = symbol.get();
    if (!cg.symbolTable.addSymbol(node.name, std::move(symbol))) {
        cg.reportError("cannot declare function '" + node.name + "' here");
    }
    return raw;
}

TemplateSymbol* ensureTemplateSymbol(TemplateDeclarationNode& node) {
    auto& cg = tessera::currentSession().codegen();

    std::string symbolName;
    if (auto* functionDecl = dynamic_cast<FunctionDeclarationNode*>(node.declaration.get())) {
        symbolName = functionDecl->name;
    }
    else if (auto* classDecl = dynamic_cast<ClassDeclarationNode*>(node.declaration.get())) {
        symbolName = classDecl->name;
    }
    else {
        return nullptr;
    }

    auto* existing = cg.symbolTable.lookup(symbolName);
    if (existing && existing->symbolType == SymbolType::TEMPLATE) {
        auto* templateSymbol = dynamic_cast<TemplateSymbol*>(existing);
        if (templateSymbol) {
            templateSymbol->typeParameters = node.typeParameters;
            templateSymbol->templateParams.clear();
            for (const auto& param : node.templateParams) {
                templateSymbol->templateParams.push_back(TemplateParam(param));
            }
            templateSymbol->declaration = node.declaration->clone();
        }
        return templateSymbol;
    }

    auto symbol = std::make_unique<TemplateSymbol>();
    symbol->name = symbolName;
    symbol->typeParameters = node.typeParameters;
    for (const auto& param : node.templateParams) {
        symbol->templateParams.push_back(TemplateParam(param));
    }
    symbol->declaration = node.declaration->clone();

    auto* raw = symbol.get();
    if (!cg.symbolTable.addSymbol(symbolName, std::move(symbol))) {
        cg.reportError("cannot declare template '" + symbolName + "' here");
    }
    return raw;
}

ClassSymbol* ensureClassSymbol(ClassDeclarationNode& node) {
    auto& cg = tessera::currentSession().codegen();
    auto* existing = cg.symbolTable.lookupClass(node.name);
    if (existing) {
        existing->isStruct = node.isStruct;
        return existing;
    }

    auto* classType = llvm::StructType::create(cg.context, node.name);
    auto symbol = std::make_unique<ClassSymbol>(node.name, classType, node.superClassName);
    symbol->isStruct = node.isStruct;
    auto* raw = symbol.get();
    if (!cg.symbolTable.addSymbol(node.name, std::move(symbol))) {
        cg.reportError("cannot declare class '" + node.name + "' here");
    }
    return raw;
}

void bindVariable(const std::string& name, const std::unique_ptr<Type>& type, bool isMutable, SymbolType symbolType = SymbolType::VARIABLE) {
    auto& cg = tessera::currentSession().codegen();
    cg.symbolTable.addSymbol(name, std::make_unique<Symbol>(name, type ? type->clone() : std::make_unique<UnknownType>(), nullptr, isMutable, symbolType));
}

bool isOwnedMoveCheckedType(const Type* type) {
    return type && type->getKind() == Type::Kind::BOX;
}

// A Copy type may be duplicated by a plain `=`/argument pass without an explicit `<-`/`clone`.
// Everything else is an owned (affine) value that must move. Primitives, references (a borrow is a
// copyable handle), function values, raw pointers and plain value-structs are Copy; classes,
// arrays, String, and owned container/smart-pointer generics own a resource and are not.
bool isCopyType(const Type* type) {
    if (!type) return true;
    switch (type->getKind()) {
        case Type::Kind::CLASS:
            if (isStructClassType(type)) return !isMoveOnlyStruct(type->getName());
            return enumOfType(type) != nullptr || isInterfaceType(type) ||
                   type->getName() == "Nat";
        case Type::Kind::ARRAY:
        case Type::Kind::BOX:
            return false;
        case Type::Kind::BASIC:
            // All basics are Copy, including String: csec strings are immutable/shared (literals are
            // static data), so copying a String handle is a cheap value copy with no ownership
            // transfer — the affine, move-only types are arrays, reference classes, box and the owned
            // container/smart-pointer generics.
            return true;
        case Type::Kind::GENERIC: {
            const std::string& n = type->getName();
            return !(n == "Array" || n == "Vector" || n == "Map" ||
                     n == "List" || n == "Shared" || n == "Weak" ||
                     n == "Tensor" || n.rfind("Tensor$", 0) == 0 || n == "Dict" || n == "Set");
        }
        case Type::Kind::TUPLE: {
            auto* t = dynamic_cast<const TupleType*>(type);
            if (!t) return true;
            // A tuple is Copy only when every element is Copy; one owned field taints the whole.
            for (const auto& e : t->elementTypes) {
                if (!isCopyType(e.get())) return false;
            }
            return true;
        }
        default:
            // BORROW/MUTABLE_BORROW/FUNCTION/POINTER/UNSAFE_POINTER/STRUCT/VARIABLE/UNKNOWN → Copy.
            return true;
    }
}

// The predicate the move-checker actually consults. `box` is always move-checked (baseline
// ownership, M0/M1). In strict mode every non-copy type joins it; otherwise only `box` moves.
bool isMoveCheckedType(const Type* type) {
    if (isOwnedMoveCheckedType(type)) return true;
    return isStrictOwnership() && type && !isCopyType(type);
}

bool isBorrowType(const Type* type) {
    return type && (type->getKind() == Type::Kind::BORROW || type->getKind() == Type::Kind::MUTABLE_BORROW);
}

bool canInitializeOwnershipType(const Type* declaredType, const Type* initType) {
    if (!declaredType || !initType) return false;
    if (auto* boxType = dynamic_cast<const BoxType*>(declaredType)) {
        return boxType->baseType && boxType->baseType->equals(*initType);
    }
    if (auto* borrowType = dynamic_cast<const BorrowType*>(declaredType)) {
        if (initType->getKind() != declaredType->getKind()) return false;
        auto* initBorrow = dynamic_cast<const BorrowType*>(initType);
        return initBorrow && borrowType->baseType && initBorrow->baseType &&
               borrowType->baseType->equals(*initBorrow->baseType);
    }
    return false;
}

std::unique_ptr<Type> unwrappedOwnershipType(const Type* type) {
    if (!type) return std::make_unique<UnknownType>();
    if (auto* boxType = dynamic_cast<const BoxType*>(type)) {
        return boxType->baseType ? boxType->baseType->clone() : std::make_unique<UnknownType>();
    }
    if (auto* borrowType = dynamic_cast<const BorrowType*>(type)) {
        return borrowType->baseType ? borrowType->baseType->clone() : std::make_unique<UnknownType>();
    }
    if (auto* unsafePointerType = dynamic_cast<const UnsafePointerType*>(type)) {
        return unsafePointerType->baseType ? unsafePointerType->baseType->clone() : std::make_unique<UnknownType>();
    }
    return const_cast<Type*>(type)->clone();
}

std::string identifierName(ASTNode* node) {
    if (auto* id = dynamic_cast<IdentifierNode*>(node)) {
        return id->value;
    }
    return "";
}

bool isMoveExpression(ASTNode* node) {
    auto* prefix = dynamic_cast<PrefixExpressionNode*>(node);
    return prefix && prefix->op == "<-";
}

bool sameFirstTypeArgument(const Type* left, const Type* right) {
    auto* l = dynamic_cast<const GenericType*>(left);
    auto* r = dynamic_cast<const GenericType*>(right);
    if (!l || !r || l->typeArguments.empty() || r->typeArguments.empty()) return false;
    if (!l->typeArguments[0] || !r->typeArguments[0]) return false;
    return l->typeArguments[0]->equals(*r->typeArguments[0]);
}

bool returnTypeMatches(const std::unique_ptr<Type>& target, const std::unique_ptr<Type>& value) {
    if (!isResolvedType(target) || !isResolvedType(value)) return true;
    return target->equals(value) ||
           (target->getName() == "Future" && value->getName() == "Future" &&
            sameFirstTypeArgument(target.get(), value.get())) ||
           (isIntegerTypeName(target) && isIntegerTypeName(value)) ||
           (isTensorLikeType(target) && isTensorLikeType(value)) ||
           (isIntegerTypeName(target) && value->getName() == "Char") ||
           (target->getName() == "Nat" && isIntegerTypeName(value)) ||
           ((target->isDoubleTy() || target->getName() == "Real") &&
            (value->isFloatTy() || value->isDoubleTy() ||
             (value->isIntegerTy() && !fixedIntegerWidth(value->getName())))) ||
           isArrayVectorAlias(target, value);
}

bool isBorrowExpression(ASTNode* node, bool* isMutableBorrow = nullptr) {
    auto* prefix = dynamic_cast<PrefixExpressionNode*>(node);
    if (!prefix) return false;
    if (prefix->op == "&" || prefix->op == "&mut") {
        if (isMutableBorrow) *isMutableBorrow = prefix->op == "&mut";
        return true;
    }
    return false;
}

std::string movedOrBorrowedIdentifier(ASTNode* node) {
    if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) {
        return identifierName(prefix->expression.get());
    }
    return identifierName(node);
}

}

using namespace checker_rules;

// A statement "diverges" when control can never fall through past it — every path returns. Moves
// performed on a diverging path never reach the code after it, so the ownership checker must not let
// them persist (memory model M3/M4: path-sensitive handling of conditionals).
bool statementDiverges(const ASTNode* stmt) {
    if (!stmt) return false;
    if (dynamic_cast<const ReturnStatementNode*>(stmt)) {
        return true;
    }
    if (auto* block = dynamic_cast<const BlockNode*>(stmt)) {
        for (const auto& s : block->statements) {
            if (statementDiverges(s.get())) return true;  // statements after it are unreachable
        }
        return false;
    }
    if (auto* ifn = dynamic_cast<const IfStatementNode*>(stmt)) {
        // An `if` diverges only when both arms exist and both diverge.
        return ifn->thenBlock && ifn->elseBlock &&
               statementDiverges(ifn->thenBlock.get()) && statementDiverges(ifn->elseBlock.get());
    }
    if (auto* match = dynamic_cast<const MatchExpressionNode*>(stmt)) {
        return !match->cases.empty() && std::all_of(match->cases.begin(), match->cases.end(),
            [](const auto& arm) { return statementDiverges(arm.second.get()); });
    }
    return false;
}

// True when `node` contains a `break` that leaves the loop whose body it is (not one of a nested loop).
bool checker_rules::containsLoopExit(ASTNode* node) {
    if (!node) return false;
    if (auto* control = dynamic_cast<LoopControlNode*>(node)) return control->isBreak;
    if (dynamic_cast<WhileStatementNode*>(node) || dynamic_cast<ForStatementNode*>(node) ||
        dynamic_cast<LambdaExpressionNode*>(node) || dynamic_cast<FunctionDeclarationNode*>(node)) {
        return false;
    }
    bool found = false;
    ast_walk::forEachChild(node, [&](ASTNode* child, std::unique_ptr<ASTNode>*) {
        if (!found && containsLoopExit(child)) found = true;
    });
    return found;
}

bool checker_rules::statementLeavesLoop(const ASTNode* stmt, bool includeContinue = false) {
    if (!stmt) return false;
    if (dynamic_cast<const ReturnStatementNode*>(stmt)) return true;
    if (auto* control = dynamic_cast<const LoopControlNode*>(stmt)) return control->isBreak || includeContinue;
    if (auto* block = dynamic_cast<const BlockNode*>(stmt)) {
        for (const auto& s : block->statements) {
            if (statementLeavesLoop(s.get(), includeContinue)) return true;
        }
        return false;
    }
    if (auto* ifn = dynamic_cast<const IfStatementNode*>(stmt)) {
        return ifn->thenBlock && ifn->elseBlock &&
               statementLeavesLoop(ifn->thenBlock.get(), includeContinue) && statementLeavesLoop(ifn->elseBlock.get(), includeContinue);
    }
    return false;
}

// A decimal literal is a Double. Where a Float is expected -- a Float variable, parameter, return value,
// or the other operand of a Float -- a literal expression (decimal and integer literals, unary minus,
// + - * /, and operands that are already Float) is evaluated as a Float instead, so `val x: Float = 0.5`
// and `x * 2.5` keep Float precision without an `f` suffix. Returns whether `node` is such an
// expression; with `apply`, retypes its Double literals to Float.
bool checker_rules::narrowDoubleLiteralsToFloat(ASTNode* node, bool apply) {
    if (!node) return false;
    if (auto* value = dynamic_cast<ValueNode*>(node)) {
        if (value->valueType == TokenType::EXPONENTIAL_LITERAL) {
            if (apply) value->type = std::make_unique<BasicType>("Float");
            return true;
        }
        return value->valueType == TokenType::FLOAT_LITERAL || value->valueType == TokenType::INTEGER_LITERAL;
    }
    if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) {
        if (unary->op != "-" && unary->op != "+") return false;
        if (!narrowDoubleLiteralsToFloat(unary->expression.get(), apply)) return false;
        if (apply) unary->type.reset();
        return true;
    }
    if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) {
        if (prefix->op != "-" && prefix->op != "+") return false;
        if (!narrowDoubleLiteralsToFloat(prefix->expression.get(), apply)) return false;
        if (apply) prefix->type.reset();
        return true;
    }
    if (auto* binary = dynamic_cast<BinaryExpressionNode*>(node)) {
        const std::string& op = binary->op;
        if (op != "+" && op != "-" && op != "*" && op != "/") return false;
        auto operandOk = [&](ASTNode* operand) {
            if (narrowDoubleLiteralsToFloat(operand, false)) return true;
            auto t = operand ? operand->getType() : nullptr;
            return t && (t->isFloatTy() || t->isIntegerTy());
        };
        if (!operandOk(binary->left.get()) || !operandOk(binary->right.get())) return false;
        if (apply) {
            narrowDoubleLiteralsToFloat(binary->left.get(), true);
            narrowDoubleLiteralsToFloat(binary->right.get(), true);
            binary->type.reset();
        }
        return true;
    }
    return false;
}

// A value of a class with a `toString()` method, shown as text (printed, or joined to a String):
// replaced by the call of that method.
bool checker_rules::wrapInToString(std::unique_ptr<ASTNode>& slot, TypeChecker& checker) {
    if (!slot) return false;
    auto valueType = stripBorrow(slot->getType());
    if (valueType->getKind() != Type::Kind::CLASS) return false;
    if (methodParameterLists(valueType->getName(), "toString", 0).empty()) return false;
    auto call = std::make_unique<MethodCallNode>();
    call->line = slot->line;
    call->object = std::move(slot);
    call->methodName = "toString";
    slot = std::move(call);
    slot->accept(checker);
    return true;
}

// When `expr` has type Double and `target` is Float, narrows its literals (see above).
static void narrowToFloatTarget(const Type* target, ASTNode* expr) {
    if (!target || !expr || !target->isFloatTy()) return;
    auto exprType = expr->getType();
    if (!exprType || !exprType->isDoubleTy()) return;
    if (narrowDoubleLiteralsToFloat(expr, false)) narrowDoubleLiteralsToFloat(expr, true);
}

// Narrows literal arguments at positions where every candidate signature takes a Float.
void checker_rules::narrowArgumentsToFloat(std::vector<std::unique_ptr<ASTNode>>& arguments,
                                   const std::vector<std::vector<const Type*>>& candidates) {
    if (candidates.empty()) return;
    BasicType floatType("Float");
    for (size_t i = 0; i < arguments.size(); ++i) {
        bool allFloat = true;
        for (const auto& params : candidates) {
            if (i >= params.size() || !params[i] || !params[i]->isFloatTy()) { allFloat = false; break; }
        }
        if (allFloat) narrowToFloatTarget(&floatType, arguments[i].get());
    }
}

// Parameter types (receiver excluded) of the methods `name` of `className` and its parents that take
// `arity` arguments.
std::vector<std::vector<const Type*>> checker_rules::methodParameterLists(const std::string& className,
                                                                   const std::string& name, size_t arity) {
    std::vector<std::vector<const Type*>> result;
    auto& table = tessera::currentSession().codegen().symbolTable;
    for (const ClassSymbol* cls = table.lookupClass(className); cls; cls = cls->superClassSymbol) {
        for (const auto& entry : cls->methods) {
            const Symbol* candidate = entry.second.get();
            if (!candidate || candidate->name != name) continue;
            auto* funcType = dynamic_cast<const FunctionType*>(candidate->type.get());
            if (!funcType) continue;
            std::vector<const Type*> params;
            for (const auto& p : funcType->parameterTypes) params.push_back(p.get());
            if (params.size() == arity + 1) params.erase(params.begin());  // registered with the receiver
            if (params.size() == arity) result.push_back(std::move(params));
        }
    }
    return result;
}

// Constructor parameter types of `className` when it takes `arity` arguments.
std::vector<std::vector<const Type*>> checker_rules::constructorParameterLists(const std::string& className, size_t arity) {
    std::vector<std::vector<const Type*>> result;
    auto* cls = tessera::currentSession().codegen().symbolTable.lookupClass(className);
    if (!cls || cls->constructorParamOrder.size() != arity) return result;
    std::vector<const Type*> params;
    for (const auto& name : cls->constructorParamOrder) {
        auto it = cls->constructorParams.find(name);
        params.push_back(it != cls->constructorParams.end() && it->second ? it->second->type.get() : nullptr);
    }
    result.push_back(std::move(params));
    return result;
}

void setStrictOwnership(bool enabled) { tessera::currentSession().strictOwnership = enabled; }
bool isStrictOwnership() { return tessera::currentSession().strictOwnership; }

namespace {
struct DiagnosticScope {
    int& line;
    int& column;
    int savedLine;
    int savedColumn;

    template<class Location>
    DiagnosticScope(int& line, int& column, const Location& location)
        : DiagnosticScope(line, column, location.line, location.column) {}

    DiagnosticScope(int& line, int& column, int nextLine, int nextColumn)
        : line(line), column(column), savedLine(line), savedColumn(column) {
        if (nextLine > 0) {
            line = nextLine;
            column = nextColumn;
        }
    }

    ~DiagnosticScope() {
        line = savedLine;
        column = savedColumn;
    }
};

}

void TypeChecker::reportError(const std::string& message, const Type* expected, const Type* actual) {
    ++errorCount;
    const auto [location, column, source] = diagnosticSource(currentLine, currentColumn);
    if (!location.file.empty()) {
        std::cerr << location.file << ":" << location.line << ":" << column << ": ";
    }
    std::string detail = message;
    if (detail.rfind("Type error: ", 0) == 0) detail.erase(0, 12);
    if (detail.rfind("Error (", 0) == 0 && detail.find("): ") != std::string::npos)
        detail.erase(0, detail.find("): ") + 3);
    std::cerr << "error: " << detail << '\n';
    if (!source.empty()) std::cerr << source << '\n';
    if (expected && actual) {
        std::cerr << "    expected: " << typeDisplayName(expected) << "\n    actual:   " << typeDisplayName(actual) << '\n';
    }
}

void TypeChecker::enterOwnershipScope() {
    ownershipScopes.emplace_back();
}

void TypeChecker::exitOwnershipScope() {
    if (!ownershipScopes.empty()) {
        const size_t depth = ownershipScopes.size();
        ownershipScopes.pop_back();
        for (auto& scope : ownershipScopes) {
            for (auto& entry : scope) {
                auto& borrows = entry.second.borrows;
                borrows.erase(std::remove_if(borrows.begin(), borrows.end(),
                    [depth](const Borrow& borrow) { return borrow.scopeDepth == depth; }), borrows.end());
            }
        }
    }
}

void TypeChecker::declareOwnership(const std::string& name, const std::unique_ptr<Type>& type) {
    if (ownershipScopes.empty()) {
        enterOwnershipScope();
    }
    OwnershipState state;
    state.owned = type && isMoveCheckedType(type.get());
    ownershipScopes.back()[name] = state;
}

TypeChecker::OwnershipState* TypeChecker::findOwnership(const std::string& name) {
    for (auto it = ownershipScopes.rbegin(); it != ownershipScopes.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) {
            return &found->second;
        }
    }
    return nullptr;
}

void TypeChecker::checkIdentifierUse(const std::string& name) {
    auto* state = findOwnership(name);
    if (state && state->initialization != Initialization::Complete) {
        reportError("Type error: use of possibly uninitialized val '" + name + "'");
    }
    if (state && state->owned && state->moved) {
        reportError("Type error: use of moved value '" + name + "'");
    }
}

bool TypeChecker::isFieldPath(ASTNode* node) {
    if (array_methods::isFlattenProperty(node)) return false;
    if (dynamic_cast<AccessFieldNode*>(node)) return true;
    auto* id = dynamic_cast<IdentifierNode*>(node);
    if (!id) return false;
    if (id->value.find('.') != std::string::npos) return true;
    if (findOwnership(id->value)) return false;
    Symbol* symbol = tessera::currentSession().codegen().symbolTable.lookup(id->value);
    return symbol && symbol->symbolType == SymbolType::FIELD;
}

static std::string fieldPathText(ASTNode* node) {
    if (auto* access = dynamic_cast<AccessFieldNode*>(node)) {
        const std::string base = fieldPathText(access->base.get());
        const std::string field = fieldPathText(access->field.get());
        return base.empty() ? field : base + "." + field;
    }
    return identifierName(node);
}

static bool dictionaryRead(ASTNode* node) {
    if (auto* access = dynamic_cast<ArrayAccessNode*>(node))
        return access->array && isDictType(access->array->getType().get());
    auto* call = dynamic_cast<MethodCallNode*>(node);
    return call && call->object && (call->methodName == "get" || call->methodName == "getOr" ||
        call->methodName == "valueAt") && isDictType(call->object->getType().get());
}

void TypeChecker::checkOwnedValueUse(ASTNode* node, const std::string& context) {
    if (!node || !isStrictOwnership()) return;
    if (isMoveExpression(node) || isBorrowExpression(node, nullptr)) return;
    auto type = node->getType();
    if (!type || !isMoveCheckedType(type.get())) return;
    if (dictionaryRead(node)) {
        reportError("Type error: " + context + " cannot take ownership of a dictionary entry");
        return;
    }
    if (auto* indexed = dynamic_cast<ArrayAccessNode*>(node)) {
        auto container = indexed->array ? indexed->array->getType() : nullptr;
        if (container && container->getName() == "Tensor") return;
        reportError("Type error: " + context + " cannot take ownership of an indexed element");
        return;
    }
    if (isFieldPath(node)) {
        reportError("Type error: " + context + " cannot take the owned field '" + fieldPathText(node) +
                    "' by value; borrow it with '&' or copy it with clone(...)");
        return;
    }
    if (auto* id = dynamic_cast<IdentifierNode*>(node)) {
        reportError("Type error: " + context + " needs '<-' to move '" + id->value +
                    "' (or '&' to borrow it, clone(...) to copy it)");
    }
}

void TypeChecker::markMoved(const std::string& name) {
    if (specificationDepth > 0) return;
    auto* state = findOwnership(name);
    if (!state) return;
    if (state->dictView) {
        reportError("Type error: cannot move a value owned by a dictionary");
        return;
    }
    if (!state->borrows.empty()) {
        reportError("Type error: cannot move '" + name + "' while it is borrowed");
    }
    if (state->owned) {
        state->moved = true;
    }
}

void TypeChecker::markBorrowed(const std::string& name, bool isMutableBorrow, const ASTNode* expression) {
    auto* state = findOwnership(name);
    if (!state) return;
    if (state->owned && state->moved) {
        reportError("Type error: cannot borrow moved value '" + name + "'");
        return;
    }
    const bool mutableBorrowed = !state->borrows.empty() && state->borrows.front().isMutable;
    if (isMutableBorrow) {
        auto* symbol = tessera::currentSession().codegen().symbolTable.lookup(name);
        if (symbol && !symbol->isMutable) {
            reportError("Type error: cannot mutably borrow immutable value '" + name + "'");
            return;
        }
        if (!state->borrows.empty() && !mutableBorrowed) {
            reportError("Type error: cannot mutably borrow '" + name + "' while immutable borrow exists");
            return;
        }
        if (mutableBorrowed) {
            reportError("Type error: cannot mutably borrow '" + name + "' more than once");
            return;
        }
    }
    else if (mutableBorrowed) {
        reportError("Type error: cannot immutably borrow '" + name + "' while mutable borrow exists");
        return;
    }
    state->borrows.push_back({ ownershipScopes.size(), isMutableBorrow, expression });
}

void TypeChecker::releaseBorrow(ASTNode* expression) {
    const auto name = movedOrBorrowedIdentifier(expression);
    auto* state = findOwnership(name.substr(0, name.find('.')));
    if (!state) return;
    auto& borrows = state->borrows;
    borrows.erase(std::remove_if(borrows.begin(), borrows.end(),
        [expression](const Borrow& borrow) { return borrow.expression == expression; }), borrows.end());
}


void TypeChecker::checkFunctionArguments(const std::vector<std::unique_ptr<ASTNode>>& arguments,
                                         const std::vector<std::unique_ptr<Type>>& parameterTypes,
                                         const std::string& callName) {
    const bool closureCall = !dynamic_cast<const FunctionSymbol*>(tessera::currentSession().codegen().symbolTable.lookup(callName));
    for (size_t i = 0; i < arguments.size(); ++i) {
        ASTNode* arg = arguments[i].get();
        Type* paramType = i < parameterTypes.size() ? parameterTypes[i].get() : nullptr;
        narrowToFloatTarget(paramType, arg);
        bool mutableBorrowArg = false;
        const bool argIsMove = isMoveExpression(arg);
        const bool argIsBorrow = isBorrowExpression(arg, &mutableBorrowArg);
        auto argType = arg ? arg->getType() : std::make_unique<UnknownType>();
        // An explicit `<-` is only required for a NAMED owned value (an identifier bound to an owned
        // local). A temporary — a literal, `new X()`, a call result, a computed value — is an rvalue
        // with no other owner, so it moves implicitly and needs no marker (as in Rust).
        const bool argIsNamedValue = arg && !identifierName(arg).empty();

        if (closureCall && !argIsBorrow && !argIsMove && !isAssignableType(paramType, argType.get())) {
            reportError("Type error: argument " + std::to_string(i + 1) + " to '" + callName +
                        "' has type '" + argType->getName() + "', expected '" + paramType->getName() + "'",
                        paramType, argType.get());
        }
        if (paramType && paramType->getKind() == Type::Kind::FUNCTION &&
            argType && argType->getKind() == Type::Kind::FUNCTION && !paramType->equals(*argType)) {
            const auto overloads = tessera::currentSession().codegen().symbolTable.functionOverloads(callName);
            const bool matchesOverload = std::any_of(overloads.begin(), overloads.end(), [&](const FunctionSymbol* candidate) {
                auto* signature = dynamic_cast<const FunctionType*>(candidate->type.get());
                return signature && signature->parameterTypes.size() == arguments.size() &&
                       signature->parameterTypes[i] && signature->parameterTypes[i]->equals(*argType);
            });
            if (!matchesOverload) {
                reportError("Type error: argument " + std::to_string(i + 1) + " to '" + callName +
                            "' has an incompatible function signature");
            }
        }

        if (paramType && isMoveCheckedType(paramType)) {
            if (argIsBorrow) {
                reportError("Type error: argument " + std::to_string(i + 1) + " to '" + callName +
                            "' takes ownership; pass it with '<-', or declare the parameter as a borrow (&T)");
            }
            else if (!argIsMove && !argIsNamedValue && isStrictOwnership() &&
                     (paramType->getKind() == Type::Kind::ARRAY ||
                      (paramType->getKind() == Type::Kind::GENERIC &&
                       (paramType->getName() == "Array" || paramType->getName() == "Vector"))) &&
                     (dynamic_cast<ArrayAccessNode*>(arg) || dynamic_cast<AccessFieldNode*>(arg))) {
                reportError("Type error: argument " + std::to_string(i + 1) + " to '" + callName +
                            "' takes ownership of an array it does not own; pass a new array or move a local with '<-'");
            }
            else if (!argIsMove && (isFieldPath(arg) || dynamic_cast<ArrayAccessNode*>(arg) || dictionaryRead(arg))) {
                checkOwnedValueUse(arg, "the call to '" + callName + "'");
            }
            else if (!argIsMove && argIsNamedValue) {
                reportError("Type error: ownership transfer to '" + callName + "' requires '<-'");
            }
        }
        else if (paramType && paramType->getKind() == Type::Kind::BORROW) {
            if (!argIsBorrow || mutableBorrowArg) {
                reportError("Type error: argument " + std::to_string(i + 1) + " to '" + callName + "' requires '&'");
            }
        }
        else if (paramType && paramType->getKind() == Type::Kind::MUTABLE_BORROW) {
            if (!argIsBorrow || !mutableBorrowArg) {
                reportError("Type error: argument " + std::to_string(i + 1) + " to '" + callName + "' requires '&mut'");
            }
        }
        else if (argIsMove) {
            reportError("Type error: '<-' argument to '" + callName + "' requires an owning parameter");
        }
        else if (argType && isMoveCheckedType(argType.get()) && argIsNamedValue) {
            reportError("Type error: ownership transfer to '" + callName + "' requires '<-'");
        }

        if (argIsMove) {
            markMoved(movedOrBorrowedIdentifier(arg));
        }
    }
}

void TypeChecker::checkTypeResolved(const std::unique_ptr<Type>& type, const std::string& context) {
    if (!isResolvedType(type)) {
        reportError("Type error: Failed to resolve type for " + context);
    }
}

std::shared_ptr<const Type> TypeChecker::provenTensor(const ASTNode* expression) const {
    const auto found = tensorShapes.find(expression);
    return found == tensorShapes.end() ? nullptr : found->second;
}

void TypeChecker::rememberTensor(const ASTNode* expression, std::shared_ptr<const Type> shape) {
    if (shape) tensorShapes[expression] = std::move(shape);
    else tensorShapes.erase(expression);
}

void TypeChecker::checkTensorLifetimes(ASTNode& root) {
    const auto stackOwner = [](const ASTNode* origin) {
        return dynamic_cast<const ClassInstanceCreationNode*>(origin) != nullptr;
    };
    if (std::none_of(tensorLifetimeUses.begin(), tensorLifetimeUses.end(),
            [&](const auto& use) { return stackOwner(use.second); })) return;

    std::vector<std::pair<const ASTNode*, const ASTNode*>> forwards;
    const auto walk = [&](const auto& self, ASTNode* node, ASTNode* parent, ASTNode* grandparent) -> void {
        if (const auto reference = tensorLifetimeUses.find(node); reference != tensorLifetimeUses.end()) {
            const auto* id = static_cast<const IdentifierNode*>(node);
            const auto* source = reference->second;
            bool localUse = tensorLifetimeOperators.count(parent) != 0;
            if (const auto* indexed = dynamic_cast<const ArrayAccessNode*>(parent)) {
                localUse = indexed->array.get() == node;
            }
            if (const auto* member = dynamic_cast<const AccessFieldNode*>(parent)) {
                const auto* component = dynamic_cast<const IdentifierNode*>(member->field.get());
                localUse = member->base.get() == node && component &&
                    (component->value == "x" || component->value == "y" || component->value == "z" || component->value == "w");
            }
            if (const auto dot = id->value.find('.'); dot != std::string::npos) {
                const auto component = id->value.substr(dot + 1);
                localUse = !isBorrowExpression(parent) &&
                    (component == "x" || component == "y" || component == "z" || component == "w");
            }
            if ((dynamic_cast<const ArrayAccessNode*>(parent) || dynamic_cast<const AccessFieldNode*>(parent)) &&
                isBorrowExpression(grandparent)) {
                auto* access = dynamic_cast<const ArrayAccessNode*>(parent);
                localUse = access && access->createsView && access->array.get() == node;
            }
            if (!localUse) {
                const auto* borrow = dynamic_cast<const PrefixExpressionNode*>(parent);
                const bool temporaryBorrow = borrow && (borrow->op == "&" || borrow->op == "&mut");
                const auto* call = dynamic_cast<const FunctionCallNode*>(temporaryBorrow ? grandparent : parent);
                if (call) {
                    if (const auto target = tensorBorrowCalls.find(call); target != tensorBorrowCalls.end()) {
                        if (!target->second) {
                            localUse = true;
                        }
                        else if (const auto declaration = tensorBorrowTargets.find(target->second);
                                 declaration != tensorBorrowTargets.end()) {
                            const auto& parameters = declaration->second->parameters;
                            const auto paired = std::min(call->arguments.size(), parameters.size());
                            for (size_t i = 0; i < paired; ++i) {
                                if (call->arguments[i].get() != (temporaryBorrow ? parent : node)) continue;
                                const auto* parameter = dynamic_cast<const ParameterNode*>(parameters[i].get());
                                if (parameter && dynamic_cast<const BorrowType*>(parameter->type.get()) &&
                                    TensorShape::tensor(parameter->type.get())) {
                                    forwards.emplace_back(source, parameter);
                                    for (auto* impl : dispatch::alternatives(call))
                                        forwards.emplace_back(source, impl->parameters[i].get());
                                    localUse = true;
                                }
                                break;
                            }
                        }
                    }
                }
            }
            if (!localUse) unsafeTensorLifetimes.insert(source);
        }
        ast_walk::forEachChild(node, [&](ASTNode* child, std::unique_ptr<ASTNode>*) {
            self(self, child, node, parent);
        });
    };
    walk(walk, &root, nullptr, nullptr);

    bool changed;
    do {
        changed = false;
        for (const auto& [source, destination] : forwards) {
            if (unsafeTensorLifetimes.count(destination)) changed |= unsafeTensorLifetimes.insert(source).second;
        }
    } while (changed);
    for (const auto* source : unsafeTensorLifetimes) {
        if (stackOwner(source)) {
            reportError("Type error: a stack Tensor cannot escape its local binding or transfer ownership");
        }
    }
}

std::shared_ptr<const Type> TypeChecker::freshIntegerValue(const std::string& name) {
    return std::make_shared<TensorAxisType>(TensorAxisType::Form::RuntimeValue,
        name + "#" + std::to_string(++nextIntegerValue));
}

static std::shared_ptr<const Type> integerLiteralSize(ASTNode* expression, const Type* destination) {
    auto* literal = dynamic_cast<ValueNode*>(expression);
    if (!literal || literal->valueType != TokenType::INTEGER_LITERAL || literal->value.empty() ||
        literal->value.front() < '1' || literal->value.front() > '9' || !destination) return nullptr;
    const auto type = literal->getType();
    if (!type->isIntegerTy() || type->getName() != destination->getName()) return nullptr;
    auto axis = std::make_shared<TypeVariableType>(literal->value);
    return TensorShape::proven(axis.get()) ? axis : nullptr;
}

void TypeChecker::setShapeBinding(const std::string& name, const Type* type, ASTNode* initializer, bool mutableBinding) {
    auto& state = ownershipScopes.back().at(name);
    state.mutableBinding = mutableBinding;
    if (ownershipScopes.size() <= shapeScopeStart) return;
    state.shapeBinding = tessera::currentSession().codegen().symbolTable.lookup(name);
    if (TensorShape::tensor(type)) state.tensorShape = provenTensor(initializer);
    if (type && type->isIntegerTy()) {
        state.integerValue = integerLiteralSize(initializer, type);
        if (!state.integerValue) state.integerValue = freshIntegerValue(name);
    }
}

TypeChecker::OwnershipState* TypeChecker::findShapeBinding(const std::string& name) {
    const auto* symbol = tessera::currentSession().codegen().symbolTable.lookup(name);
    for (size_t scope = ownershipScopes.size(); scope > shapeScopeStart; --scope) {
        auto& bindings = ownershipScopes[scope - 1];
        if (auto found = bindings.find(name); found != bindings.end()) {
            return symbol && found->second.shapeBinding == symbol ? &found->second : nullptr;
        }
    }
    return nullptr;
}

void TypeChecker::changeShapeBinding(const std::string& name, ASTNode* value, bool expose) {
    if (auto* state = findShapeBinding(name)) {
        state->addressExposed |= expose;
        state->integerValue = state->addressExposed ? nullptr : integerLiteralSize(value, state->shapeBinding->type.get());
        state->tensorShape = state->addressExposed || !TensorShape::tensor(state->shapeBinding->type.get())
            ? nullptr : provenTensor(value);
    }
}

void TypeChecker::forgetMutableShapes(bool expose) {
    for (auto& scope : ownershipScopes) {
        for (auto& [name, state] : scope) {
            if (state.mutableBinding) {
                state.addressExposed |= expose;
                state.integerValue.reset();
                state.tensorShape.reset();
            }
        }
    }
}

void TypeChecker::checkTensorConstructor(ClassInstanceCreationNode& node) {
    rememberTensor(&node, nullptr);
    node.type.reset();
    if (node.templateArgs.size() < 2) return;
    auto resolvedType = node.getType();
    auto* resolved = dynamic_cast<GenericType*>(resolvedType.get());
    if (!resolved) return;
    const size_t rank = TensorShape::rank(*resolved);
    for (size_t i = 1; i <= rank; ++i) {
        const auto* axis = dynamic_cast<const TensorAxisType*>(node.templateArgs[i].get());
        if (!axis || axis->form != TensorAxisType::Form::RuntimeReference) {
            if (!TensorShape::proven(node.templateArgs[i].get())) return;
            continue;
        }
        const std::string name = axis->getName();
        auto* symbol = tessera::currentSession().codegen().symbolTable.lookup(name);
        if (!symbol || !symbol->type || !symbol->type->isIntegerTy() ||
            (symbol->symbolType != SymbolType::VARIABLE && symbol->symbolType != SymbolType::FIELD)) {
            reportError("Type error: Tensor axis " + std::to_string(i) +
                        " requires an integer size, got '" + name + "'");
            return;
        }
        checkIdentifierUse(name);
        auto value = freshIntegerValue(name);
        auto* state = findShapeBinding(name);
        if (state && !state->addressExposed) {
            if (!state->integerValue) state->integerValue = value;
            value = state->integerValue;
        }
        resolved->typeArguments[i] = const_cast<Type*>(value.get())->clone();
    }
    node.type = resolvedType->clone();
    rememberTensor(&node, std::move(resolvedType));
}

void TypeChecker::checkContractExtent(FunctionCallNode& node) {
    node.type = std::make_unique<BasicType>("Long");
    if (extentScope == ExtentScope::None || !returnFunction || returnFunction->isSpecification ||
        returnFunction->isAsync || returnFunction->isUnsafe || !returnFunction->body) {
        reportError("Type error: extent is available only in contracts of direct, safe functions with a body");
        return;
    }
    if (node.arguments.size() != 2 || !node.explicitTypeArgs.empty()) {
        reportError("Type error: extent expects a tensor and a zero-based axis literal");
        return;
    }
    const auto* id = dynamic_cast<const IdentifierNode*>(node.arguments[0].get());
    const Type* type = nullptr;
    if (id && id->value == "result" && extentScope == ExtentScope::Output) {
        type = returnFunction->returnType.get();
    } else if (id) {
        for (const auto& argument : returnFunction->parameters) {
            const auto* p = dynamic_cast<const ParameterNode*>(argument.get());
            if (p && p->name == id->value && !p->isMutable) type = p->type.get();
        }
    }
    const auto* tensor = TensorShape::tensor(type);
    if (!tensor || type->getKind() == Type::Kind::MUTABLE_BORROW) {
        reportError("Type error: extent requires a read-only tensor parameter or tensor result");
        return;
    }
    const auto* literal = dynamic_cast<const ValueNode*>(node.arguments[1].get());
    size_t axis = 0;
    if (literal && literal->valueType == TokenType::INTEGER_LITERAL) {
        const auto& text = literal->value;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, axis);
        if (parsed.ec == std::errc{} && parsed.ptr == end && axis < TensorShape::rank(*tensor)) {
            node.resolution->extentAxis = axis;
            extentFunctions.insert(returnFunction);
            tensorBorrowCalls[&node] = nullptr;
            return;
        }
    }
    reportError("Type error: extent requires a zero-based integer literal below tensor rank " +
                std::to_string(TensorShape::rank(*tensor)));
}

void TypeChecker::checkTensorReturn(ASTNode* expression) {
    if (!requiredReturnShape) return;
    const auto actual = provenTensor(expression);
    const auto error = TensorShape::match(requiredReturnShape, actual.get());
    if (!error.empty()) reportError("Type error: tensor return: " + error);
}

void TypeChecker::checkTensorCall(FunctionCallNode& node, const FunctionType& signature,
                                  const FunctionDeclarationNode* declaration) {
    node.type.reset();
    if (node.arguments.size() != signature.parameterTypes.size()) {
        reportError("Type error: wrong number of arguments to '" + node.functionName + "'");
        return;
    }
    TensorShape::CallConstraints constraints;
    node.axisChecks.clear();
    for (size_t i = 0; i < node.arguments.size(); ++i) {
        const auto* required = signature.parameterTypes[i].get();
        if (!TensorShape::tensor(required)) continue;
        const auto actual = provenTensor(node.arguments[i].get());
        const auto error = TensorShape::match(required, actual.get(), &constraints, i);
        if (!error.empty()) {
            reportError("Type error: argument " + std::to_string(i + 1) + " to '" + node.functionName + "': " + error);
            return;
        }
    }
    if (declaration) dispatch::bind(node, declaration, &constraints);
    node.axisChecks = std::move(constraints.checks);
    node.type = TensorShape::substitute(signature.returnType.get(), constraints.bindings);
    if (TensorShape::tensor(node.type.get())) rememberTensor(&node, node.type->clone());
}

void TypeChecker::foldRequired(std::unique_ptr<ASTNode>& expression, const std::string& binding) {
    try {
        auto value = ctfe::evaluate(expression.get(), constants, constantFunctions, globalConstants);
        auto literal = std::holds_alternative<bool>(value)
            ? std::make_unique<ValueNode>(std::get<bool>(value) ? "true" : "false", TokenType::BOOLEAN_LITERAL)
            : std::make_unique<ValueNode>(std::to_string(std::get<int32_t>(value)), TokenType::INTEGER_LITERAL);
        literal->line = expression->line;
        literal->column = expression->column;
        literal->accept(*this);
        expression = std::move(literal);
        if (!binding.empty()) constants[binding] = value;
    } catch (const std::runtime_error& error) {
        reportError(error.what());
    }
}

static bool isRefcountHandleType(const Type* type);

bool checker_rules::invalidInitializer(const std::unique_ptr<Type>& declared, const std::unique_ptr<Type>& initType) {
    if (isResolvedType(declared) && isResolvedType(initType) &&
        (fixedIntegerWidth(declared->getName()) || fixedIntegerWidth(initType->getName())))
        return !declared->equals(initType);
    if (declared && declared->getKind() == Type::Kind::FUNCTION && initType && initType->getKind() == Type::Kind::FUNCTION)
        return !declared->equals(*initType);
    return isResolvedType(declared) && isResolvedType(initType) &&
        !declared->equals(initType) &&
        !((declared->getName() == "Bool" && initType->getName() == "Boolean") ||
          (declared->getName() == "Boolean" && initType->getName() == "Bool")) &&
        !(declared->isIntegerTy() && initType->isIntegerTy()) &&
        !(isI64IntegerAlias(declared) && isIntegerTypeName(initType)) &&
        !((declared->isDoubleTy() || declared->getName() == "Real") &&
          (initType->isIntegerTy() || initType->isFloatTy() || initType->isDoubleTy())) &&
        !(declared->getName() == "Nat" &&
          (initType->isIntegerTy() || isIntegerTypeName(initType) || initType->getName() == "Nat")) &&
        !canInitializeOwnershipType(declared.get(), initType.get()) &&
        !(declared->getKind() == Type::Kind::GENERIC && initType->getKind() == Type::Kind::GENERIC &&
          declared->getName() == initType->getName() &&
          (declared->getName() == "Shared" || declared->getName() == "Weak" ||
           (declared->getName() == "Future" && sameFirstTypeArgument(declared.get(), initType.get())))) &&
        !(isTensorLikeType(declared) && isTensorLikeType(initType)) &&
        !isArrayVectorAlias(declared, initType) &&
        !initType->isSubtypeOf(declared) &&
        !declared->isSubtypeOf(initType);
}

void TypeChecker::visit(VariableDeclarationNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (specificationDepth > 0) ghostVariables.insert(node.name);
    else ghostVariables.erase(node.name);
    if (node.hasExplicitType && containsNamedAxes(node.type.get())) {
        reportError("Type error: named tensor dimensions belong to function signatures");
    }
    if (node.initializer) {
        // `val d: Dict<K, V> = {...}` (including an empty `{}`) takes its type from the annotation.
        if (auto* dictLiteral = dynamic_cast<DictLiteralNode*>(node.initializer.get())) {
            if (node.hasExplicitType && (isDictType(node.type.get()) || isSetType(node.type.get()))) {
                dictLiteral->type = node.type->clone();
            }
        }
        const auto* savedStackTensor = allowedStackTensor;
        const auto* construction = dynamic_cast<const ClassInstanceCreationNode*>(node.initializer.get());
        if (construction && construction->stackTensor && !node.isField &&
            dynamic_cast<const FunctionSymbol*>(tessera::currentSession().codegen().symbolTable.getCurrentSymbol())) {
            allowedStackTensor = construction;
        }
        auto* savedView = viewInitializer;
        viewInitializer = currentReturnType && !node.isField && !node.isMutable && !node.hasExplicitType
            ? node.initializer.get() : nullptr;
        visitExpecting(node.initializer.get(), node.hasExplicitType ? node.type.get() : nullptr);
        viewInitializer = savedView;
        allowedStackTensor = savedStackTensor;
        if (construction && construction->stackTensor && node.hasExplicitType) {
            const auto actual = provenTensor(construction);
            if (actual && !TensorShape::match(node.type.get(), actual.get()).empty()) {
                reportError("Type error: a stack Tensor initializer must match its binding type");
            }
        }
        if (node.hasExplicitType) coerceToInterface(node.initializer, node.type.get());
        if (node.isConstexpr && !node.isMutable && !hasErrors()) {
            DiagnosticScope marker(currentLine, currentColumn, node.mandatory);
            foldRequired(node.initializer, node.name);
            if (!currentReturnType && !node.isField && !hasErrors()) globalConstants[node.name] = constants.at(node.name);
        } else {
            constants.erase(node.name);
        }
        auto initType = node.initializer->getType();
        if (!isResolvedType(initType)) {
            if (auto* ifNode = dynamic_cast<IfStatementNode*>(node.initializer.get())) {
                auto thenType = ifNode->thenBlock ? ifNode->thenBlock->getType() : std::make_unique<UnknownType>();
                auto elseType = ifNode->elseBlock ? ifNode->elseBlock->getType() : std::make_unique<UnknownType>();
                if (isResolvedType(thenType) && isResolvedType(elseType) && thenType->equals(elseType)) {
                    initType = thenType->clone();
                }
                else if (isResolvedType(thenType)) {
                    initType = thenType->clone();
                }
                else if (isResolvedType(elseType)) {
                    initType = elseType->clone();
                }
            }
            else if (auto* matchNode = dynamic_cast<MatchExpressionNode*>(node.initializer.get())) {
                for (const auto& casePair : matchNode->cases) {
                    if (!casePair.second) {
                        continue;
                    }
                    auto caseType = casePair.second->getType();
                    if (isResolvedType(caseType)) {
                        initType = caseType->clone();
                        break;
                    }
                }
            }
        }

        if (node.type && node.hasExplicitType) {
            narrowToFloatTarget(node.type.get(), node.initializer.get());
            initType = node.initializer->getType();
        }
        if (node.type) {
            if ((!node.hasExplicitType || !isResolvedType(node.type)) && isResolvedType(initType)) {
                node.type = initType->clone();
            }
            else if (invalidInitializer(node.type, initType)) {
                reportError(
                    "Type error: Variable '" + node.name + "' declared as '" +
                    node.type->getName() + "' but initialized with '" + initType->getName() + "'", node.type.get(), initType.get());
            }
        }
        else {
            node.type = initType ? initType->clone() : std::make_unique<UnknownType>();
        }
    }
    else if (!node.type) {
        reportError("Type error: Variable '" + node.name + "' has no type and no initializer");
        node.type = std::make_unique<UnknownType>();
    }

    // Owned-wrapper globals (box/Shared/Weak declared at module scope) are not yet supported: they
    // need a startup constructor to run their heap initialization and a shutdown pass to release
    // them, and moving a box bound at module scope currently loops in codegen. Reject with a clear
    // diagnostic instead of hanging or silently mis-lowering. Scalar globals (Int, Bool, …) are fine
    // and unaffected; owned values kept in function scope keep their deterministic destruction. No
    // fixture declares an owned global, so this is a pure hang-to-error improvement.
    if (tessera::currentSession().codegen().symbolTable.getCurrentSymbol() == nullptr && !node.isField) {
        const bool ownedWrapperGlobal =
            node.type->getKind() == Type::Kind::BOX ||
            (node.type->getKind() == Type::Kind::GENERIC &&
             (node.type->getName() == "Shared" || node.type->getName() == "Weak"));
        if (ownedWrapperGlobal) {
            reportError("Type error: owned global '" + node.name + "' of type '" +
                        node.type->getName() + "' is not supported; keep owned values (box/Shared/"
                        "Weak) in function scope where construction and destruction are deterministic");
        }
    }

    const bool dictView = dictionaryRead(node.initializer.get()) && isMoveCheckedType(node.type.get()) && !node.isField;
    if (node.initializer && !dictView) {
        checkOwnedValueUse(node.initializer.get(), "initializing '" + node.name + "'");
        std::vector<ASTNode*> branches;
        if (auto* ifNode = dynamic_cast<IfStatementNode*>(node.initializer.get())) {
            branches = { ifNode->thenBlock.get(), ifNode->elseBlock.get() };
        }
        else if (auto* match = dynamic_cast<MatchExpressionNode*>(node.initializer.get())) {
            for (auto& item : match->cases) branches.push_back(item.second.get());
        }
        for (ASTNode* branch : branches) {
            ASTNode* yielded = branch;
            if (auto* block = dynamic_cast<BlockNode*>(branch)) {
                yielded = block->statements.empty() ? nullptr : block->statements.back().get();
            }
            auto* id = dynamic_cast<IdentifierNode*>(yielded);
            if (id && (findOwnership(id->value) || isFieldPath(id))) {
                checkOwnedValueUse(id, "initializing '" + node.name + "'");
            }
        }
    }
    bindVariable(node.name, node.type, node.isMutable, node.isField ? SymbolType::FIELD : SymbolType::VARIABLE);
    declareOwnership(node.name, node.type);
    auto* local = findOwnership(node.name);
    local->dictView = dictView;
    if (!node.initializer) {
        constants.erase(node.name);
        if (node.isField || node.isMutable || !node.hasExplicitType || !shapeScopeStart || node.isConstexpr) {
            reportError("Type error: only explicitly typed local val bindings may defer initialization: '" + node.name + "'");
        } else if (isBorrowType(node.type.get()) || isRefcountHandleType(node.type.get()) ||
                   node.type->getKind() == Type::Kind::BOX) {
            reportError("Type error: '" + node.name + "' requires an initializer at declaration for its ownership type");
        }
        local->initialization = Initialization::Pending;
        local->declarationScope = ownershipScopes.size();
    }
    local->localTensor = currentReturnType && !node.isField && !node.isMutable &&
        dynamic_cast<ClassInstanceCreationNode*>(node.initializer.get()) && TensorShape::tensor(node.type.get());
    if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node.initializer.get())) {
        if (auto* access = dynamic_cast<ArrayAccessNode*>(prefix->expression.get()); access && access->createsView) {
            local->viewRank = access->viewRank;
            access->viewRank = 0;
        }
    }
    if (!node.isField) setShapeBinding(node.name, node.type.get(), node.initializer.get(), node.isMutable);
    if (const auto* construction = dynamic_cast<const ClassInstanceCreationNode*>(node.initializer.get());
        construction && construction->stackTensor) {
        findOwnership(node.name)->tensorLifetime = construction;
    }
}

namespace {

const EnumInfo* pendingEnumDeclaration(const VariableDeclarationNode* declaration) {
    if (!declaration || declaration->hasExplicitType || declaration->isField) return nullptr;
    auto* construct = dynamic_cast<const EnumConstructNode*>(declaration->initializer.get());
    if (!construct || !construct->typeArguments.empty()) return nullptr;
    const EnumInfo* info = findEnum(construct->enumName);
    if (!info || info->typeParameters.empty()) return nullptr;
    const EnumVariantInfo* variant = info->variant(construct->variantName);
    if (!variant || !construct->arguments.empty()) return nullptr;
    return info;
}

bool namesVariable(const ASTNode* node, const std::string& name) {
    if (auto* prefix = dynamic_cast<const PrefixExpressionNode*>(node)) {
        if (prefix->op == "&" || prefix->op == "&mut" || prefix->op == "<-") node = prefix->expression.get();
    }
    auto* identifier = dynamic_cast<const IdentifierNode*>(node);
    return identifier && identifier->value == name;
}

std::unique_ptr<Type> constructedEnumType(ASTNode* value, const EnumInfo& info) {
    if (auto* call = dynamic_cast<FunctionCallNode*>(value)) {
        auto* symbol = tessera::currentSession().codegen().symbolTable.lookup(call->functionName);
        auto* signature = symbol ? dynamic_cast<const FunctionType*>(symbol->type.get()) : nullptr;
        if (signature && signature->returnType && enumOfType(signature->returnType.get()) == &info) {
            return signature->returnType->clone();
        }
        return nullptr;
    }
    auto* construct = dynamic_cast<EnumConstructNode*>(value);
    if (!construct || findEnum(construct->enumName) != &info) return nullptr;
    if (!construct->typeArguments.empty()) {
        return std::make_unique<ClassType>(enumInstanceClass(info, construct->typeArguments));
    }
    const EnumVariantInfo* variant = info.variant(construct->variantName);
    if (!variant || variant->fieldTypes.size() != construct->arguments.size()) return nullptr;
    std::vector<std::unique_ptr<Type>> bound(info.typeParameters.size());
    for (size_t i = 0; i < construct->arguments.size(); ++i) {
        const auto fieldName = variant->fieldTypes[i]->getName();
        for (size_t k = 0; k < info.typeParameters.size(); ++k) {
            if (fieldName == info.typeParameters[k] && !bound[k] && construct->arguments[i]) {
                auto argType = construct->arguments[i]->getType();
                if (argType && argType->getKind() != Type::Kind::UNKNOWN && argType->getName() != "Real") {
                    bound[k] = std::move(argType);
                }
            }
        }
    }
    for (const auto& b : bound) if (!b) return nullptr;
    return std::make_unique<ClassType>(enumInstanceClass(info, bound));
}

std::unique_ptr<Type> constrainingType(ASTNode* node, const std::string& name, const EnumInfo& info,
                                       const Type* returnType) {
    auto sameEnum = [&](const Type* type) -> std::unique_ptr<Type> {
        if (type && enumOfType(type) == &info) return const_cast<Type*>(type)->clone();
        return nullptr;
    };
    if (auto* ret = dynamic_cast<ReturnStatementNode*>(node)) {
        if (namesVariable(ret->expression.get(), name)) return sameEnum(returnType);
    }
    if (auto* call = dynamic_cast<FunctionCallNode*>(node)) {
        auto* symbol = tessera::currentSession().codegen().symbolTable.lookup(call->functionName);
        auto* signature = symbol ? dynamic_cast<const FunctionType*>(symbol->type.get()) : nullptr;
        for (size_t i = 0; signature && i < call->arguments.size() && i < signature->parameterTypes.size(); ++i) {
            if (namesVariable(call->arguments[i].get(), name)) return sameEnum(signature->parameterTypes[i].get());
        }
    }
    if (auto* assignment = dynamic_cast<AssignmentExpressionNode*>(node)) {
        if (namesVariable(assignment->left.get(), name)) return constructedEnumType(assignment->right.get(), info);
    }
    if (auto* assignment = dynamic_cast<AssignmentNode*>(node)) {
        if (assignment->name == name) return constructedEnumType(assignment->expression.get(), info);
    }
    if (auto* declaration = dynamic_cast<VariableDeclarationNode*>(node)) {
        if (declaration->hasExplicitType && namesVariable(declaration->initializer.get(), name)) {
            return sameEnum(declaration->type.get());
        }
    }
    return nullptr;
}

void inferPendingEnumDeclarations(ASTNode& body, const Type* returnType) {
    struct Pending { VariableDeclarationNode* declaration; const EnumInfo* info; };
    std::vector<Pending> pending;
    auto walk = [&](auto& self, ASTNode* node) -> void {
        if (dynamic_cast<LambdaExpressionNode*>(node)) return;
        for (auto it = pending.begin(); it != pending.end();) {
            if (auto type = constrainingType(node, it->declaration->name, *it->info, returnType)) {
                it->declaration->type = std::move(type);
                it->declaration->hasExplicitType = true;
                it = pending.erase(it);
            }
            else {
                ++it;
            }
        }
        auto* declaration = dynamic_cast<VariableDeclarationNode*>(node);
        ast_walk::forEachChild(node, [&](ASTNode* child, std::unique_ptr<ASTNode>*) { self(self, child); });
        if (const EnumInfo* info = pendingEnumDeclaration(declaration)) {
            pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const Pending& p) { return p.declaration->name == declaration->name; }), pending.end());
            pending.push_back({declaration, info});
        }
    };
    walk(walk, &body);
}

}

void TypeChecker::visit(FunctionDeclarationNode& node) {
    llvm::SaveAndRestore<ctfe::Env> saveBindings(constants);
    for (auto& param : node.parameters)
        if (auto* p = dynamic_cast<ParameterNode*>(param.get())) constants.erase(p->name);
    llvm::SaveAndRestore<const FunctionDeclarationNode*> current(returnFunction, &node);
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    if (node.isSpecification) ++specificationDepth;
    std::set<std::string> savedGhostVariables = std::move(ghostVariables);
    ghostVariables.clear();
    auto* functionSymbol = ensureFunctionSymbol(node);
    const auto declaredType = node.getType();
    const auto& signature = static_cast<const FunctionType&>(*declaredType);
    const bool shapeSignature = TensorShape::hasSignature(signature);
    const auto checkShapePosition = [this](const Type* type) {
        if (containsNamedAxes(type) && !TensorShape::symbolic(type)) {
            reportError("Type error: named tensor dimensions require a direct Tensor parameter or result");
        }
    };
    checkShapePosition(signature.returnType.get());
    for (const auto& parameter : signature.parameterTypes) checkShapePosition(parameter.get());
    if (shapeSignature) {
        if (cg.symbolTable.getCurrentSymbol() || node.name == "main" || node.isExternal || node.isIntrinsic || node.isAsync || !node.body) {
            reportError("Type error: named tensor dimensions require a directly callable function with a body");
        }
        std::set<std::string> inputAxes;
        for (const auto& parameter : signature.parameterTypes) {
            const auto names = TensorShape::variables(parameter.get());
            inputAxes.insert(names.begin(), names.end());
        }
        for (const auto& name : TensorShape::variables(signature.returnType.get())) {
            if (!inputAxes.count(name)) {
                reportError("Type error: tensor return dimension '" + name + "' is absent from the parameters of '" + node.name + "'");
            }
        }
    }
    checkFunctionBody(node, functionSymbol, shapeSignature);
    ghostVariables = std::move(savedGhostVariables);
    if (node.isSpecification) --specificationDepth;
    if (!checkingProgram) checkTensorLifetimes(node);
}

void TypeChecker::checkFunctionBody(FunctionDeclarationNode& node, FunctionSymbol* symbol, bool shapeSignature) {
    auto& cg = tessera::currentSession().codegen();
    const bool direct = node.contracts && !cg.symbolTable.getCurrentSymbol() &&
                        cg.symbolTable.functionOverloads(node.name).size() == 1;
    llvm::SaveAndRestore<ExtentScope> extent(extentScope, ExtentScope::None);
    llvm::SaveAndRestore<size_t> shapes(shapeScopeStart, ownershipScopes.size());
    llvm::SaveAndRestore<const Type*> resultShape(requiredReturnShape,
        shapeSignature && TensorShape::tensor(node.returnType.get()) ? node.returnType.get() : nullptr);
    SymbolTable::SymbolContext context(cg.symbolTable, symbol);
    cg.symbolTable.enterScope();
    enterOwnershipScope();

    for (auto& param : node.parameters) {
        if (param) {
            param->accept(*this);
            auto* parameterNode = dynamic_cast<ParameterNode*>(param.get());
            if (parameterNode) {
                bindVariable(parameterNode->name, parameterNode->type,
                    parameterNode->type && parameterNode->type->getKind() == Type::Kind::MUTABLE_BORROW);
                declareOwnership(parameterNode->name, parameterNode->type);
                setShapeBinding(parameterNode->name, parameterNode->type.get(), nullptr, false);
                if (dynamic_cast<const BorrowType*>(parameterNode->type.get()) &&
                    TensorShape::tensor(parameterNode->type.get())) {
                    findOwnership(parameterNode->name)->tensorLifetime = parameterNode;
                }
                if (shapeSignature && TensorShape::tensor(parameterNode->type.get())) {
                    findOwnership(parameterNode->name)->tensorShape = parameterNode->type->clone();
                }
            }
        }
    }

    if (node.contracts) {
        for (auto& definition : node.contracts->definitions) {
            auto* local = dynamic_cast<FunctionDeclarationNode*>(definition.get());
            if (!local) continue;
            specificationFunctions.insert(local->name);
            local->accept(*this);
        }
        // `requires` sees the parameters; `ensures` also sees `result`, the returned value.
        if (direct) extentScope = ExtentScope::Input;
        for (auto& clause : node.contracts->requiresClauses) checkContractClause(clause, "requires", true);
        extentScope = ExtentScope::None;
        for (auto& clause : node.contracts->decreases) checkContractClause(clause, "decreases", false);
        cg.symbolTable.enterScope();
        if (node.returnType && !node.returnType->isVoidTy() && node.returnType->getName() != "Unit") {
            bindVariable("result", node.returnType, false);
        }
        if (direct) extentScope = ExtentScope::Output;
        for (auto& clause : node.contracts->ensuresClauses) checkContractClause(clause, "ensures", true);
        extentScope = ExtentScope::None;
        cg.symbolTable.exitScope();
    }

    llvm::SaveAndRestore<int> unsafeDepth(unsafeContextDepth, unsafeContextDepth + int(node.isUnsafe));
    llvm::SaveAndRestore<bool> async(inAsyncFunction, node.isAsync);
    llvm::SaveAndRestore<int> loops(loopDepth, 0);
    llvm::SaveAndRestore<const Type*> resultType(currentReturnType, node.returnType.get());

    if (node.body) {
        inferPendingEnumDeclarations(*node.body, node.returnType.get());
        const int undefinedNamesBefore = undefinedNameErrors;
        blockResultExpected = node.returnType.get();
        node.body->accept(*this);
        blockResultExpected = nullptr;
        // An expression-bodied `def f(): Float = 0.5` returns its last expression.
        if (node.returnType && !node.body->statements.empty()) {
            narrowToFloatTarget(node.returnType.get(), node.body->statements.back().get());
            if (isFieldPath(node.body->statements.back().get()) || dictionaryRead(node.body->statements.back().get())) {
                checkOwnedValueUse(node.body->statements.back().get(), "the result of '" + node.name + "'");
            }
        }
        auto bodyType = node.body->getType();
        if (!statementDiverges(node.body.get())) checkTensorReturn(node.body.get());

        if (node.returnType) {
            if (undefinedNameErrors == undefinedNamesBefore &&
                !node.returnType->isVoidTy() && !returnTypeMatches(node.returnType, bodyType)) {
                reportError(
                    "Type error: Function '" + node.name + "' declared to return '" +
                    node.returnType->getName() + "' but returns '" + bodyType->getName() + "'", node.returnType.get(), bodyType.get());
            }
        }
        else if (isResolvedType(bodyType)) {
            node.returnType = bodyType->clone();
        }
    }

    exitOwnershipScope();
}

void TypeChecker::visit(ExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    checkTypeResolved(node.getType(), "expression");
}

// `a op b` where a's class (or struct) overloads `op`: one of those overloads must accept b's type.
// Template instances are distinct classes, so GF<7> + GF<11> is rejected here.
static std::string displayClassName(const std::string& name) {
    const size_t dollar = name.find('$');
    if (dollar == std::string::npos) return name;
    std::string text = name.substr(0, dollar) + "<";
    std::string rest = name.substr(dollar + 1);
    for (char& c : rest) if (c == '$') c = ',';
    size_t pos = 0;
    while ((pos = rest.find(',', pos)) != std::string::npos) { rest.replace(pos, 1, ", "); pos += 2; }
    return text + rest + ">";
}

bool TypeChecker::checkClassOperatorOperand(const std::string& op, const Type* leftType, const Type* rightType) {
    if (!leftType || !rightType || leftType->getKind() != Type::Kind::CLASS) return true;
    if (rightType->getKind() == Type::Kind::UNKNOWN) return true;
    auto& table = tessera::currentSession().codegen().symbolTable;
    ClassSymbol* classSymbol = table.lookupClass(leftType->getName());
    if (!classSymbol) return true;
    const std::string name = "operator" + op;
    bool overloaded = false;
    for (const ClassSymbol* cls = classSymbol; cls; cls = cls->superClassSymbol) {
        for (const auto& entry : cls->methods) {
            const Symbol* candidate = entry.second.get();
            if (!candidate || candidate->name != name) continue;
            auto* funcType = dynamic_cast<const FunctionType*>(candidate->type.get());
            if (!funcType || funcType->parameterTypes.empty()) continue;  // the unary form
            // Registered without the receiver while type checking, with it once generated.
            const bool generated = llvm::isa_and_nonnull<llvm::Function>(candidate->value);
            if (generated && funcType->parameterTypes.size() != 2) continue;
            if (!generated && funcType->parameterTypes.size() != 1) continue;
            overloaded = true;
            const auto& parameter = funcType->parameterTypes.back();
            if (!parameter || parameter->equals(*rightType) || rightType->isSubtypeOf(*parameter) ||
                isNumericWidening(*rightType, *parameter)) {
                return true;
            }
        }
    }
    if (!overloaded) return true;
    reportError("Type error: no 'operator" + op + "' of " + displayClassName(leftType->getName()) +
                " accepts an operand of type " + displayClassName(rightType->getName()));
    return false;
}

static bool isOperatorName(const std::string& name) {
    return name.size() > 8 && name.rfind("operator", 0) == 0 &&
        !std::isalnum(static_cast<unsigned char>(name[8])) && name[8] != '_';
}

static bool isOperatorRecord(const Type& type) {
    return type.getKind() == Type::Kind::CLASS && type.getName() != "Nat" && type.getName() != "String";
}

FunctionDeclarationNode* TypeChecker::matchOperatorTemplate(const std::string& name, Type& lhs,
                                                            Type* rhs, bool& ambiguous) {
    for (auto& entry : operatorInstances) {
        auto* fn = static_cast<FunctionDeclarationNode*>(entry.get());
        if (fn->name == name && fn->parameters.size() == (rhs ? 2 : 1) &&
            fn->parameters[0]->getType()->getName() == lhs.getName() &&
            (!rhs || fn->parameters[1]->getType()->getName() == rhs->getName())) return fn;
    }
    std::unique_ptr<FunctionDeclarationNode> match;
    for (auto& entry : operatorTemplates) {
        auto& declaration = static_cast<TemplateDeclarationNode&>(*entry);
        auto& function = static_cast<FunctionDeclarationNode&>(*declaration.declaration);
        if (function.name != name) continue;
        auto instance = specializeOperator(declaration, lhs, rhs);
        if (!instance) continue;
        if (match) {
            ambiguous = true;
            return nullptr;
        }
        match = std::move(instance);
    }
    auto* result = match.get();
    if (result) operatorInstances.push_back(std::move(match));
    return result;
}

bool TypeChecker::resolveOperator(ASTNode& node, const std::string& op, bool custom, bool& global,
                                  ASTNode* lhs, ASTNode* rhs) {
    auto left = lhs ? lhs->getType() : nullptr;
    auto right = rhs ? rhs->getType() : nullptr;
    if (!left || (rhs && !right)) return false;
    if (!custom && left->getKind() != Type::Kind::CLASS && (!right || right->getKind() != Type::Kind::CLASS))
        return false;
    auto& table = tessera::currentSession().codegen().symbolTable;
    bool ambiguous, member;
    auto* symbol = table.lookupOperator(op, *left, right.get(), ambiguous, member);
    if (member) return false;
    FunctionDeclarationNode* instance = nullptr;
    if (!symbol && !operatorTemplates.empty() &&
        (table.lookupClass(left->getName()) || (right && table.lookupClass(right->getName()))))
        instance = matchOperatorTemplate("operator" + op, *left, right.get(), ambiguous);
    if ((!symbol && !instance) || ambiguous) {
        if (custom || ambiguous) {
            reportError(std::string("Type error: ") + (ambiguous ? "ambiguous" : "no matching") + " operator '" + op + "'");
            return true;
        }
        return false;
    }
    global = true;
    node.type = instance ? instance->returnType->clone()
                         : static_cast<FunctionType*>(symbol->type.get())->returnType->clone();
    for (auto* operand : {lhs, rhs}) {
        if (!operand || !isMoveCheckedType(operand->getType().get())) continue;
        if (isFieldPath(operand)) checkOwnedValueUse(operand, "the operator '" + op + "'");
        else if (auto* id = dynamic_cast<IdentifierNode*>(operand)) markMoved(id->value);
    }
    return true;
}

void TypeChecker::visit(BinaryExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.left) node.left->accept(*this);
    const bool shortCircuit = node.op == "and" || node.op == "or" || node.op == "&&" || node.op == "||";
    if (shortCircuit) forgetMutableShapes();
    if (node.right) {
        llvm::SaveAndRestore<size_t> boundary(initializationBoundary, shortCircuit ? ownershipScopes.size() : initializationBoundary);
        node.right->accept(*this);
    }
    if (shortCircuit) forgetMutableShapes();
    if (node.op == "implicit*") {
        auto lhs = node.left->getType();
        auto rhs = node.right->getType();
        node.op = TensorShape::tensor(lhs.get()) && TensorShape::tensor(rhs.get()) ? "@implicit" : "*";
    }
    if (resolveOperator(node, node.op, node.customOperator, node.globalOperator, node.left.get(), node.right.get())) return;
    if (node.op == "*" && node.left && dynamic_cast<IdentifierNode*>(node.right.get())) {
        auto left = node.left->getType();
        auto right = node.right->getType();
        if (left && left->getKind() == Type::Kind::CLASS && right && right->getName() == "Tensor") {
            auto& table = tessera::currentSession().codegen().symbolTable;
            bool ambiguous, member;
            table.lookupOperator(node.op, *left, right.get(), ambiguous, member);
            if (!member && !ambiguous) {
                BorrowType borrowed(right, false);
                table.lookupOperator(node.op, *left, &borrowed, ambiguous, member);
                if (member) {
                    auto operand = std::make_unique<PrefixExpressionNode>("&", std::move(node.right));
                    operand->line = operand->expression->line;
                    operand->column = operand->expression->column;
                    node.right = std::move(operand);
                    node.right->accept(*this);
                }
            }
        }
    }
    if (node.left && node.right) {
        auto lhs = node.left->getType();
        auto rhs = node.right->getType();
        const bool shift = node.op == "<<" || node.op == ">>";
        if (!shift && lhs && fixedIntegerWidth(lhs->getName())) {
            contextualizeInteger(node.right.get(), lhs.get());
            rhs = node.right->getType();
        } else if (!shift && rhs && fixedIntegerWidth(rhs->getName())) {
            contextualizeInteger(node.left.get(), rhs.get());
            lhs = node.left->getType();
        }
        if (isResolvedType(lhs) && isResolvedType(rhs) &&
            (fixedIntegerWidth(lhs->getName()) || fixedIntegerWidth(rhs->getName())) &&
            !lhs->equals(rhs) && !(shift && lhs->isIntegerTy() && rhs->isIntegerTy()) &&
            !(node.op == "+" && (lhs->isStringTy() || rhs->isStringTy())) &&
            node.op != "in" && node.op != "notin") {
            reportError("Type error: operator '" + node.op + "' requires matching integer types", lhs.get(), rhs.get());
            return;
        }
    }
    narrowFloatOperands(node);
    visitBinaryExpression(node);
    if (node.op == "@" || node.op == "@implicit" || node.op == "inner" || node.op == "outer" || node.op == "tensor" ||
        node.op == "+" || node.op == "-" || node.op == "*" || node.op == "/") {
        auto isTensorOperand = [](ASTNode* operand) {
            auto type = operand ? operand->getType() : nullptr;
            return type && (TensorShape::tensor(type.get()) || type->isIntegerTy() ||
                            type->isFloatTy() || type->isDoubleTy());
        };
        if ((tensorLifetimeUses.count(node.left.get()) || tensorLifetimeUses.count(node.right.get())) &&
            isTensorOperand(node.left.get()) && isTensorOperand(node.right.get())) {
            tensorLifetimeOperators.insert(&node);
        }
    }
    rememberTensor(&node, nullptr);
    const auto leftShape = provenTensor(node.left.get());
    const auto rightShape = provenTensor(node.right.get());
    if (!leftShape && !rightShape) return;
    if (node.op == "@" || node.op == "@implicit") {
        const auto* left = TensorShape::tensor(leftShape.get());
        const auto* right = TensorShape::tensor(rightShape.get());
        if (left && right && TensorShape::rank(*left) == 2 && TensorShape::rank(*right) == 2 &&
            TensorShape::sameAxis(left->typeArguments[2].get(), right->typeArguments[1].get())) {
            auto result = std::make_shared<GenericType>(*left);
            result->typeArguments[2] = right->typeArguments[2]->clone();
            rememberTensor(&node, std::move(result));
        }
    }
    else if (node.op == "+" || node.op == "-" || node.op == "*" || node.op == "/") {
        if (leftShape && rightShape) {
            auto* lhs = TensorShape::tensor(leftShape.get());
            auto* rhs = TensorShape::tensor(rightShape.get());
            if (node.latexArithmetic && lhs && rhs && TensorShape::rank(*lhs) != TensorShape::rank(*rhs))
                rememberTensor(&node, TensorShape::rank(*lhs) > TensorShape::rank(*rhs) ? leftShape : rightShape);
            else if (TensorShape::match(leftShape.get(), rightShape.get()).empty()) rememberTensor(&node, leftShape);
        }
        else if (auto* scalar = leftShape ? node.right.get() : node.left.get()) {
            const auto type = scalar->getType();
            if (type && (type->isIntegerTy() || type->isFloatTy() || type->isDoubleTy())) {
                rememberTensor(&node, leftShape ? leftShape : rightShape);
            }
        }
    }
}

void TypeChecker::narrowFloatOperands(BinaryExpressionNode& node) {
    const std::string& op = node.op;
    const bool numeric = op == "+" || op == "-" || op == "*" || op == "/" || op == "%" || op == "**" ||
        op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=";
    if (op == "+" && node.left && node.right) {
        auto l = node.left->getType();
        auto r = node.right->getType();
        if (l && r && (l->isStringTy() || r->isStringTy())) {
            if (!l->isStringTy() && wrapInToString(node.left, *this)) node.type.reset();
            if (!r->isStringTy() && wrapInToString(node.right, *this)) node.type.reset();
        }
    }
    if (!numeric || !node.left || !node.right) return;
    auto leftType = node.left->getType();
    auto rightType = node.right->getType();
    if ((op == "==" || op == "!=")) {
        const EnumInfo* leftEnum = enumOfType(leftType.get());
        const EnumInfo* rightEnum = enumOfType(rightType.get());
        if (leftEnum || rightEnum) {
            if (leftEnum != rightEnum || leftType->getName() != rightType->getName()) {
                reportError("Type error: cannot compare '" + typeDisplayName(leftType.get()) + "' with '" +
                            typeDisplayName(rightType.get()) + "'");
                return;
            }
            if (leftEnum->hasPayload) {
                reportError("Type error: values of enum '" + leftEnum->name + "' carry data and cannot be compared "
                            "with " + op + "; use match");
                return;
            }
            node.left = std::make_unique<AccessFieldNode>(std::move(node.left), std::make_unique<IdentifierNode>(enumTagField()));
            node.right = std::make_unique<AccessFieldNode>(std::move(node.right), std::make_unique<IdentifierNode>(enumTagField()));
            node.type.reset();
            return;
        }
    }
    if (leftType && leftType->isFloatTy()) narrowToFloatTarget(leftType.get(), node.right.get());
    if (rightType && rightType->isFloatTy()) narrowToFloatTarget(rightType.get(), node.left.get());
    node.type.reset();
}

void TypeChecker::visitBinaryExpression(BinaryExpressionNode& node) {
    if (node.left && node.right) {
        auto leftType = node.left->getType();
        auto rightType = node.right->getType();
        if (node.op == "<" || node.op == "<=" || node.op == ">" || node.op == ">=") {
            auto isBool = [](const Type* type) {
                return type && (type->getName() == "Bool" || type->getName() == "Boolean");
            };
            if (isBool(leftType.get()) || isBool(rightType.get())) {
                reportError("Type error: operator '" + node.op + "' cannot order '" + typeDisplayName(leftType.get()) +
                            "' and '" + typeDisplayName(rightType.get()) +
                            "'; to bound a value write 'a < x < b' (a comparison chain)");
                return;
            }
        }
        if (!checkClassOperatorOperand(node.op, leftType.get(), rightType.get())) {
            return;
        }
        if (leftType && leftType->getKind() == Type::Kind::CLASS && rightType && isMoveCheckedType(rightType.get())) {
            if (isFieldPath(node.right.get())) {
                checkOwnedValueUse(node.right.get(), "the operator '" + node.op + "'");
            }
            else if (auto* id = dynamic_cast<IdentifierNode*>(node.right.get())) {
                markMoved(id->value);
            }
        }
        if ((node.op == "in" || node.op == "notin") && isSetType(rightType.get())) {
            checkDictValue(setElementType(rightType.get()), node.left.get(), "set element");
        }
        else if ((isSetType(leftType.get()) || isSetType(rightType.get())) &&
                 !(node.op == "+" && (leftType->isStringTy() || rightType->isStringTy()))) {  // "s=" + set
            if (!isSetBinaryOperator(node.op)) {
                reportError("Type error: operator '" + node.op + "' is not defined for sets");
                return;
            }
            if (!setBinaryOperatorType(node.op, leftType.get(), rightType.get())) {
                reportError("Type error: set operator '" + node.op + "' needs two sets with the same element type, got '" +
                            typeDisplayName(leftType.get()) + "' and '" + typeDisplayName(rightType.get()) + "'");
                return;
            }
        }
    }
    auto resolved = node.getType();
    if (!isResolvedType(resolved)) {
        node.type = std::make_unique<BasicType>("Real");
        return;
    }
}

void TypeChecker::visit(ProgramNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    checkingProgram = true;
    constants.clear();
    globalConstants.clear();
    constantFunctions.clear();
    enterOwnershipScope();
    std::unordered_map<std::string, size_t> functionCounts;
    std::set<std::string> shapeFunctions;
    std::set<std::vector<std::string>> operators;
    operatorTemplates.clear();
    operatorInstances.clear();
    for (auto& statement : node.statements) {
        ASTNode* declaration = statement.get();
        while (auto* attribute = dynamic_cast<AttributeNode*>(declaration)) declaration = attribute->target.get();
        if (auto* templated = dynamic_cast<TemplateDeclarationNode*>(declaration)) {
            ast_walk::walk(templated->declaration.get(), nullptr, [&](ASTNode* child, std::unique_ptr<ASTNode>*) {
                const auto* function = dynamic_cast<const FunctionDeclarationNode*>(child);
                const auto* parameter = dynamic_cast<const ParameterNode*>(child);
                if ((function && containsNamedAxes(function->returnType.get())) ||
                    (parameter && containsNamedAxes(parameter->type.get()))) {
                    reportError("Type error: named tensor dimensions are unsupported in template signatures");
                }
                return true;
            });
            declaration = templated->declaration.get();
        }
        if (auto* function = dynamic_cast<FunctionDeclarationNode*>(declaration)) {
            ++functionCounts[function->name];
            auto type = function->getType();
            if (TensorShape::hasSignature(static_cast<const FunctionType&>(*type))) {
                shapeFunctions.insert(function->name);
                if (function->isIntrinsic || function->isExternal) {
                    reportError("Type error: named tensor dimensions require a directly callable function with a body");
                }
            }
        }
    }
    for (const auto& name : shapeFunctions) {
        if (functionCounts.at(name) > 1) {
            reportError("Type error: function '" + name + "' with named tensor dimensions cannot be overloaded");
        }
    }
    forEachInterfaceMethod([&](const std::string&, FunctionDeclarationNode* method) {
        auto type = method->getType();
        if (containsNamedAxes(type.get())) reportError("Type error: interface methods cannot bind named tensor dimensions");
    });
    indexCallSignatures(&node);
    expandTemplateBodies(&node, callReport());
    for (auto& statement : node.statements) {
        auto* declaration = dynamic_cast<TemplateDeclarationNode*>(statement.get());
        if (!declaration) continue;
        auto* fn = dynamic_cast<FunctionDeclarationNode*>(declaration->declaration.get());
        if (!fn || !isOperatorName(fn->name)) continue;
        bool hasRecord = false;
        for (auto& parameter : fn->parameters) {
            auto type = parameter->getType();
            if (type->getKind() == Type::Kind::GENERIC || isOperatorRecord(*type)) hasRecord = true;
        }
        if (!hasRecord) reportError("Type error: " + fn->name + " requires a user-defined operand");
        operatorTemplates.push_back(std::move(statement));
    }
    node.statements.erase(std::remove(node.statements.begin(), node.statements.end(), nullptr), node.statements.end());
    // Templates and class names first, so that applied template types in signatures (`Opt<Int>`) can
    // be resolved to their instance classes before function signatures are registered.
    for (auto& stmt : node.statements) {
        if (auto* templateNode = dynamic_cast<TemplateDeclarationNode*>(stmt.get())) {
            ensureTemplateSymbol(*templateNode);
        }
        else if (auto* classNode = dynamic_cast<ClassDeclarationNode*>(stmt.get())) {
            ensureClassSymbol(*classNode);
        }
    }
    normalizeAppliedTemplateTypes(&node);
    std::map<std::string, VariableDeclarationNode*> declarations;
    for (auto& slot : node.statements) {
        auto* binding = dynamic_cast<VariableDeclarationNode*>(slot.get());
        if (binding && binding->isConstexpr && !binding->isMutable) declarations.emplace(binding->name, binding);
    }
    std::set<std::string> completed;
    std::vector<std::string> path;
    auto checkDependencies = [&](auto&& visit, VariableDeclarationNode& binding) -> void {
        if (completed.count(binding.name) || hasErrors()) return;
        auto cycle = std::find(path.begin(), path.end(), binding.name);
        if (cycle != path.end()) {
            DiagnosticScope marker(currentLine, currentColumn, binding.mandatory);
            std::string chain;
            for (; cycle != path.end(); ++cycle) chain += *cycle + " -> ";
            reportError("CE_CYCLE: " + chain + binding.name);
            return;
        }
        path.push_back(binding.name);
        ast_walk::walk(binding.initializer.get(), nullptr, [&](ASTNode* child, std::unique_ptr<ASTNode>*) {
            if (auto* id = dynamic_cast<IdentifierNode*>(child)) {
                auto target = declarations.find(id->value);
                if (target != declarations.end()) visit(visit, *target->second);
            }
            return !hasErrors();
        });
        path.pop_back();
        completed.insert(binding.name);
    };
    for (auto& entry : declarations) checkDependencies(checkDependencies, *entry.second);
    for (auto& slot : node.statements) {
        // `[@Attribute] def f(...)`: register the declaration under its attributes as well.
        ASTNode* stmtNode = slot.get();
        bool importedFunction = false;
        while (auto* attribute = dynamic_cast<AttributeNode*>(stmtNode)) {
            if (auto* call = dynamic_cast<const FunctionCallNode*>(attribute->expr.get())) {
                const auto& name = call->functionName;
                importedFunction |= name == "DllImport" || name == "StaticLibraryImport" ||
                                    name == "CppImport" || name == "CxxImport";
            }
            if (auto* id = dynamic_cast<const IdentifierNode*>(attribute->expr.get())) {
                importedFunction |= id->value == "DllImport";
            }
            stmtNode = attribute->target.get();
        }
        if (!stmtNode) continue;

        if (auto* functionNode = dynamic_cast<FunctionDeclarationNode*>(stmtNode)) {
            if (functionCounts[functionNode->name] == 1) constantFunctions.emplace(functionNode->name, functionNode);
            if (functionNode->isSpecification) specificationFunctions.insert(functionNode->name);
            if (isOperatorName(functionNode->name)) {
                auto type = functionNode->getType();
                const auto& params = static_cast<const FunctionType&>(*type).parameterTypes;
                std::vector<std::string> key{functionNode->name};
                bool userType = false;
                for (const auto& param : params) {
                    key.push_back(param->getName());
                    if (isOperatorRecord(*param)) userType = true;
                }
                if (!userType) reportError("Type error: " + functionNode->name + " requires a user-defined operand");
                if (!operators.insert(key).second) reportError("Type error: duplicate " + functionNode->name + " overload");
            }
            auto* symbol = ensureFunctionSymbol(*functionNode);
            if (!importedFunction && functionNode->body && !functionNode->isExternal &&
                !functionNode->isIntrinsic && !functionNode->isAsync && !functionNode->isUnsafe) {
                tensorBorrowTargets[symbol] = functionNode;
            }
        }
        else if (auto* classNode = dynamic_cast<ClassDeclarationNode*>(stmtNode)) {
            auto* owner = ensureClassSymbol(*classNode);
            auto registerField = [](auto& fields, const auto& field) {
                fields[field.name] = std::make_unique<Symbol>(field.name,
                    field.type ? field.type->clone() : std::make_unique<UnknownType>(),
                    nullptr, field.isMutable, SymbolType::FIELD);
            };
            for (const auto& param : classNode->constructorParams) {
                if (auto* p = dynamic_cast<ParameterNode*>(param.get())) {
                    registerField(owner->constructorParams, *p);
                    owner->constructorParamOrder.push_back(p->name);
                }
            }
            if (auto* body = dynamic_cast<ClassBodyNode*>(classNode->body.get())) {
                for (const auto& field : body->fields) {
                    if (auto* f = dynamic_cast<VariableDeclarationNode*>(field.get())) registerField(owner->fields, *f);
                }
            }
        }
        else if (auto* objectNode = dynamic_cast<ObjectDeclarationNode*>(stmtNode)) {
            auto& cg = tessera::currentSession().codegen();
            if (!cg.symbolTable.lookup(objectNode->name)) {
                cg.symbolTable.addSymbol(objectNode->name, std::make_unique<NamespaceSymbol>(objectNode->name));
            }
        }
        else if (auto* templateNode = dynamic_cast<TemplateDeclarationNode*>(stmtNode)) {
            ensureTemplateSymbol(*templateNode);
        }
    }

    for (auto& stmt : node.statements) stmt->accept(*this);
    for (size_t i = 0; i < operatorInstances.size() && !hasErrors(); ++i) {
        auto& fn = static_cast<FunctionDeclarationNode&>(*operatorInstances[i]);
        for (auto& parameter : fn.parameters) {
            auto type = parameter->getType();
            std::string base;
            std::vector<std::unique_ptr<Type>> args;
            if (templateInstanceArguments(type->getName(), &base, &args)) instantiateTemplateClass(base, args);
        }
        fn.accept(*this);
    }
    for (auto& instance : operatorInstances) node.statements.push_back(std::move(instance));
    operatorInstances.clear();
    for (auto* fn : extentFunctions) {
        const auto found = functionValueUses.find(fn);
        if (found == functionValueUses.end()) continue;
        llvm::SaveAndRestore<int> line(currentLine, found->second.first);
        llvm::SaveAndRestore<int> column(currentColumn, found->second.second);
        reportError("Type error: function '" + fn->name + "' has a tensor extent contract and must be called directly");
    }
    ast_walk::walk(&node, nullptr, [](ASTNode* part, std::unique_ptr<ASTNode>* slot) {
        auto* stage = dynamic_cast<PipelineCallNode*>(part);
        if (slot && stage && stage->method) {
            auto method = std::move(stage->method);
            *slot = std::move(method);
        }
        return true;
    });
    if (nextMacroBinding && !hasErrors()) {
        ast_walk::walk(&node, nullptr, [](ASTNode*, std::unique_ptr<ASTNode>* slot) {
            while (slot) {
                auto* call = dynamic_cast<FunctionCallNode*>(slot->get());
                if (!call || call->functionName != "$expanded" || call->arguments.size() != 1) break;
                auto* block = dynamic_cast<BlockNode*>(call->arguments.front().get());
                if (!block || block->statements.size() != 2) break;
                auto* binding = dynamic_cast<VariableDeclarationNode*>(block->statements.front().get());
                auto* result = dynamic_cast<IdentifierNode*>(block->statements.back().get());
                if (!binding || !result || binding->name != result->value || !binding->initializer) break;
                auto input = std::move(binding->initializer);
                *slot = std::move(input);
            }
            return true;
        });
    }
    checkTensorLifetimes(node);
    checkingProgram = false;
    exitOwnershipScope();
}

void TypeChecker::visit(ClassDeclarationNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    auto* classSymbol = ensureClassSymbol(node);
    SymbolTable::SymbolContext context(cg.symbolTable, classSymbol);
    cg.symbolTable.enterScope();
    enterOwnershipScope();

    // Bind `this` to the class type so field and method accesses through it resolve during type
    // checking (otherwise `this` caches the numeric default and breaks codegen).
    {
        std::unique_ptr<Type> thisType = std::make_unique<ClassType>(node.name);
        bindVariable("this", thisType, false);
    }
    auto validateField = [&](const std::string& name, const Type* type) {
        if (!type || !isStrictOwnership()) return;
        if (type->getKind() == Type::Kind::TUPLE && !typeIsCopy(type))
            reportError("Type error: owned tuple field '" + name + "' requires a named struct");
        if (node.isStruct && !isMoveOnlyStruct(node.name) && !typeIsCopy(type))
            reportError("Type error: declare the owned field '" + name + "' with an explicit supported type");
    };
    for (auto& param : node.constructorParams) {
        if (param) {
            param->accept(*this);
            auto* parameterNode = dynamic_cast<ParameterNode*>(param.get());
            if (!parameterNode) {
                continue;
            }
            validateField(parameterNode->name, parameterNode->type.get());
            bindVariable(parameterNode->name, parameterNode->type, parameterNode->isMutable, SymbolType::FIELD);
            declareOwnership(parameterNode->name, parameterNode->type);
        }
    }
    auto* classBody = dynamic_cast<ClassBodyNode*>(node.body.get());
    if (classBody) {
        for (auto& field : classBody->fields) {
            if (!field) {
                continue;
            }
            auto* fieldNode = dynamic_cast<VariableDeclarationNode*>(field.get());
            if (!fieldNode) {
                continue;
            }
            classSymbol->fields.erase(fieldNode->name);
            fieldNode->accept(*this);
            validateField(fieldNode->name, fieldNode->type.get());
        }
        for (auto& method : classBody->methods) {
            if (!method) {
                continue;
            }
            auto* functionNode = dynamic_cast<FunctionDeclarationNode*>(method.get());
            if (functionNode && classSymbol->methods.count(functionNode->name) == 0) {
                classSymbol->methods[functionNode->name] =
                    std::make_unique<FunctionSymbol>(functionNode->name, functionNode->getType(), nullptr, false, SymbolType::METHOD);
            }
        }
        classBody->accept(*this);
    }
    else if (node.body) {
        node.body->accept(*this);
    }

    exitOwnershipScope();
}

void TypeChecker::visit(ObjectDeclarationNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    auto* symbol = cg.symbolTable.lookup(node.name);
    if (!symbol) {
        cg.symbolTable.addSymbol(node.name, std::make_unique<NamespaceSymbol>(node.name));
        symbol = cg.symbolTable.lookup(node.name);
    }

    SymbolTable::SymbolContext context(cg.symbolTable, symbol);
    cg.symbolTable.enterScope();
    enterOwnershipScope();

    if (node.body) {
        node.body->accept(*this);
    }

    exitOwnershipScope();
}

void TypeChecker::mergeMovedFrom(
    const std::vector<std::unordered_map<std::string, OwnershipState>>& source) {
    const size_t n = std::min(ownershipScopes.size(), source.size());
    for (size_t i = 0; i < n; ++i) {
        for (const auto& entry : source[i]) {
            if (!entry.second.moved) continue;
            auto it = ownershipScopes[i].find(entry.first);
            if (it != ownershipScopes[i].end()) {
                it->second.moved = true;
            }
        }
    }
}

void TypeChecker::visit(IfStatementNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.condition) {
        node.condition->accept(*this);
        checkTypeResolved(node.condition->getType(), "if condition");
    }

    // Path-sensitive move analysis (M3/M4). Evaluate both arms from the same pre-branch state, then
    // join only the paths that fall through: a value is moved after the `if` iff it is moved on some
    // surviving path. A branch that diverges (always returns) contributes no post-branch moves, so a
    // `<-` inside `if (c) { return f(<- x); }` no longer falsely marks `x` moved for the code after.
    auto before = ownershipScopes;

    if (node.thenBlock) {
        node.thenBlock->accept(*this);
    }
    const auto thenFlow = branchFlow(node.thenBlock.get(), loopDepth, statementDiverges(node.thenBlock.get()));
    const auto afterThen = std::move(ownershipScopes);
    if (thenFlow.breaks) loopExitStates.back().push_back(afterThen);

    // The else arm runs on the false path, from the pre-branch state — not the then arm's state.
    ownershipScopes = before;
    if (node.elseBlock) {
        node.elseBlock->accept(*this);
    }
    const auto elseFlow = branchFlow(node.elseBlock.get(), loopDepth, statementDiverges(node.elseBlock.get()));
    const auto afterElse = std::move(ownershipScopes);
    if (elseFlow.breaks) loopExitStates.back().push_back(afterElse);

    // Join the surviving paths. With no else arm, the false path falls through with `before` (no
    // extra moves), which is exactly what starting from `before` and skipping the else merge gives.
    ownershipScopes = std::move(before);
    for (size_t i = 0; i < ownershipScopes.size(); ++i) {
        for (auto& [name, state] : ownershipScopes[i]) {
            const auto& left = afterThen[i].at(name);
            const auto& right = afterElse[i].at(name);
            state.moved |= (thenFlow.joinsMoves() && left.moved) || (elseFlow.joinsMoves() && right.moved);
            const auto& thenState = thenFlow.joinsMoves() ? left : right;
            const auto& elseState = elseFlow.joinsMoves() ? right : left;
            if (!thenFlow.fallsThrough) state.initialization = right.initialization;
            else if (!elseFlow.fallsThrough) state.initialization = left.initialization;
            else state.initialization = thenState.initialization == elseState.initialization
                ? thenState.initialization : Initialization::Conditional;
            state.addressExposed = thenState.addressExposed || elseState.addressExposed;
            state.integerValue = !state.addressExposed &&
                TensorShape::sameAxis(thenState.integerValue.get(), elseState.integerValue.get())
                ? thenState.integerValue : nullptr;
            state.tensorShape = !state.addressExposed && thenState.tensorShape && elseState.tensorShape &&
                TensorShape::match(thenState.tensorShape.get(), elseState.tensorShape.get()).empty()
                ? thenState.tensorShape : nullptr;
        }
    }

    const auto thenShape = provenTensor(node.thenBlock.get());
    const auto elseShape = provenTensor(node.elseBlock.get());
    rememberTensor(&node, thenShape && elseShape && TensorShape::match(thenShape.get(), elseShape.get()).empty()
        ? thenShape : nullptr);

    if (thenFlow.diverges && !elseFlow.diverges && node.elseBlock)
        node.type = node.elseBlock->getType();
    else
        node.type = node.getType();
}

void TypeChecker::visitLoopBody(ASTNode* body, size_t outerScopes) {
    forgetMutableShapes();
    const LoopEntry beforeBody(ownershipScopes, outerScopes);
    loopExitStates.emplace_back();
    ++loopDepth;
    llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
    body->accept(*this);
    --loopDepth;
    auto exits = std::move(loopExitStates.back());
    loopExitStates.pop_back();
    for (const auto& error : beforeBody.repeatedMoveErrors(ownershipScopes, body, "loop body"))
        reportError(error);
    for (const auto& exit : exits) mergeMovedFrom(exit);
    forgetMutableShapes();
}

void TypeChecker::visit(ForStatementNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    if (node.tokenStream) node.tokenStream->accept(*this);
    if (node.iterableExpr) {
        node.iterableExpr->accept(*this);
    }
    cg.symbolTable.enterScope();
    enterOwnershipScope();
    auto sourceType = (node.iterableExpr && !node.isRange) ? node.iterableExpr->getType() : nullptr;
    const auto* borrow = dynamic_cast<const BorrowType*>(sourceType.get());
    const auto& iterableType = borrow && borrow->baseType ? borrow->baseType : sourceType;
    if (isSetType(iterableType.get())) {
        // `for (x <- s)` binds each element in insertion order.
        if (!node.tokenValue.empty()) {
            reportError("Type error: a set is iterated with one variable: for (x <- s)");
        }
        const Type* elementType = setElementType(iterableType.get());
        bindVariable(node.variable, cloneType(elementType), false);
        declareOwnership(node.variable, cloneType(elementType));
    }
    else if (isDictType(iterableType.get())) {
        // `for (k <- d)` binds each key; `for (k, v <- d)` binds the key and its value.
        const Type* keyType = dictKeyType(iterableType.get());
        const Type* valueType = dictValueType(iterableType.get());
        const std::string keyName = node.tokenValue.empty() ? node.variable : node.tokenValue;
        bindVariable(keyName, cloneType(keyType), false);
        declareOwnership(keyName, cloneType(keyType));
        if (!node.tokenValue.empty()) {
            bindVariable(node.variable, cloneType(valueType), false);
            declareOwnership(node.variable, cloneType(valueType));
        }
    }
    else {
        std::unique_ptr<Type> elementType;
        if (auto* arrayType = dynamic_cast<ArrayType*>(iterableType.get())) {
            if (arrayType->elementType) elementType = arrayType->elementType->clone();
        }
        else if (auto* genericType = dynamic_cast<GenericType*>(iterableType.get())) {
            const std::string base = genericType->baseType ? genericType->baseType->getName() : "";
            if ((base == "Array" || base == "Vector") && !genericType->typeArguments.empty() &&
                genericType->typeArguments[0]) {
                elementType = genericType->typeArguments[0]->clone();
            }
        }
        if (!elementType && !node.isRange && !node.tokenStream && isResolvedType(iterableType)) {
            reportError("Type error: cannot iterate over a value of type '" + typeDisplayName(iterableType.get()) +
                        "' in for (" + node.variable + " <- ...); iterate an array, a range (a to b, a until b), "
                        "a Dict or a Set");
        }
        if (!elementType) elementType = std::make_unique<BasicType>("Int");
        bindVariable(node.variable, elementType, false);
        declareOwnership(node.variable, elementType);
    }
    visitLoopContracts(node);
    if (node.body) {
        visitLoopBody(node.body.get(), ownershipScopes.size() - 1);
    }
    exitOwnershipScope();
    cg.symbolTable.exitScope();
}

void TypeChecker::visit(ReturnStatementNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.expression) {
        visitExpecting(node.expression.get(), currentReturnType);
        coerceToInterface(node.expression, currentReturnType);
        narrowToFloatTarget(currentReturnType, node.expression.get());
        auto result = node.expression->getType();
        if (currentReturnType && result && (fixedIntegerWidth(currentReturnType->getName()) ||
            fixedIntegerWidth(result->getName())) && !isAssignableType(currentReturnType, result.get()))
            reportError("Type error: incompatible integer return", currentReturnType, result.get());
        // Borrow escape (memory model §6): a borrow of a local dangles once the function returns.
        // The MVP forbids returning references outright rather than introducing lifetime
        // parameters, so `return &x` / `return &mut x` is always rejected.
        bool isMutableBorrow = false;
        if (isBorrowExpression(node.expression.get(), &isMutableBorrow)) {
            const std::string name = movedOrBorrowedIdentifier(node.expression.get());
            reportError("Type error: reference to local '" + name +
                        "' escapes its function; return the value itself (move it with '<-' at the "
                        "call site) or return an owned copy with clone(" + name + ")");
        }
        if (isFieldPath(node.expression.get()) || dynamic_cast<ArrayAccessNode*>(node.expression.get()) ||
            dictionaryRead(node.expression.get())) checkOwnedValueUse(node.expression.get(), "return");
        if (auto* id = dynamic_cast<IdentifierNode*>(node.expression.get())) {
            if (auto* state = findOwnership(id->value); state && state->dictView)
                reportError("Type error: cannot return an entry owned by a dictionary");
            Symbol* source = tessera::currentSession().codegen().symbolTable.lookup(id->value);
            const bool returnsBorrow = currentReturnType && (currentReturnType->getKind() == Type::Kind::BORROW ||
                                                              currentReturnType->getKind() == Type::Kind::MUTABLE_BORROW);
            if (source && source->type && !returnsBorrow &&
                (source->type->getKind() == Type::Kind::BORROW || source->type->getKind() == Type::Kind::MUTABLE_BORROW)) {
                reportError("Type error: cannot return the borrow '" + id->value + "' as an owned value; return clone(" +
                            id->value + ")");
            }
        }
        checkTypeResolved(node.expression->getType(), "return expression");
    }
    if (returnFunction && returnFunction->body && !returnFunction->body->statements.empty() &&
        returnFunction->body->statements.back().get() != &node) {
        const auto& target = returnFunction->returnType;
        auto actual = node.getType();
        if (target && !target->isVoidTy() && !returnTypeMatches(target, actual)) {
            reportError("return type mismatch", target.get(), actual.get());
        }
    }
    checkTensorReturn(node.expression.get());
}

void TypeChecker::visit(BlockNode& node) {
    llvm::SaveAndRestore<ctfe::Env> saveBindings(constants);
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    if (node.isSpecification) {
        ++specificationDepth;
        for (auto& stmt : node.statements) {
            if (!stmt) continue;
            if (stmt->line > 0) currentLine = stmt->line;
            stmt->accept(*this);
        }
        --specificationDepth;
        node.type = std::make_unique<BasicType>("Unit");
        return;
    }
    cg.symbolTable.enterScope();
    enterOwnershipScope();
    if (node.isUnsafeContext) {
        ++unsafeContextDepth;
    }
    std::unique_ptr<Type> lastType = std::make_unique<UnknownType>();
    const Type* resultExpected = blockResultExpected;
    blockResultExpected = nullptr;
    for (auto& stmt : node.statements) {
        if (stmt) {
            if (resultExpected && &stmt == &node.statements.back()) visitExpecting(stmt.get(), resultExpected);
            else stmt->accept(*this);
            auto stmtType = stmt->getType();
            if (stmtType) {
                lastType = std::move(stmtType);
            }
        }
    }
    node.type = std::move(lastType);
    rememberTensor(&node, node.statements.empty() ? nullptr : provenTensor(node.statements.back().get()));
    if (node.isUnsafeContext) {
        --unsafeContextDepth;
    }
    exitOwnershipScope();
    cg.symbolTable.exitScope();
}

static bool copiesIntoTensorElements(ASTNode* target) {
    auto* access = dynamic_cast<ArrayAccessNode*>(target);
    if (!access || !access->array) return false;
    auto container = access->array->getType();
    return container && (container->getName() == "Tensor" || container->getName().rfind("Tensor$", 0) == 0);
}

static bool isRefcountHandleType(const Type* type) {
    return type && type->getKind() == Type::Kind::GENERIC && (type->getName() == "Shared" || type->getName() == "Weak");
}

void TypeChecker::visit(AssignmentNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (auto* state = findOwnership(node.name); state && (state->viewRank || !state->borrows.empty()))
        reportError("Type error: cannot assign a view or borrowed value");
    if (node.expression) {
        node.expression->accept(*this);
    }
    Symbol* target = tessera::currentSession().codegen().symbolTable.lookup(node.name);
    if (target && isRefcountHandleType(target->type.get())) {
        reportError("Type error: a " + target->type->getName() + " handle '" + node.name +
                    "' cannot be reassigned; declare a new binding instead");
    }
    changeShapeBinding(node.name, node.expression.get());
}

void TypeChecker::visit(ClassBodyNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    for (auto& field : node.fields) {
        if (field) {
            field->accept(*this);
        }
    }
    for (auto& method : node.methods) {
        if (method) {
            method->accept(*this);
        }
    }
}

void TypeChecker::visit(ParameterNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    checkTypeResolved(node.getType(), "parameter");
}

// Whether a value of type `source` may be stored where `target` is expected (numeric conversions
// are applied by code generation).
bool checker_rules::isAssignableType(const Type* target, const Type* source) {
    if (!target || !source || target->getKind() == Type::Kind::UNKNOWN || source->getKind() == Type::Kind::UNKNOWN) return true;
    if (target->getKind() == Type::Kind::VARIABLE || source->getKind() == Type::Kind::VARIABLE) return true;
    if (target->equals(*source) || source->isSubtypeOf(*target)) return true;
    if (fixedIntegerWidth(target->getName()) || fixedIntegerWidth(source->getName())) return false;
    auto numeric = [](const Type* t) { return t->isIntegerTy() || t->isFloatTy() || t->isDoubleTy() || t->getName() == "Real" || t->getName() == "Long"; };
    if (numeric(target) && numeric(source)) return true;
    auto boolean = [](const Type* t) { return t->getName() == "Bool" || t->getName() == "Boolean"; };
    if (boolean(target) && boolean(source)) return true;
    if (target->getName() == source->getName()) return true;
    return false;
}

// Binds the enum's type parameters by matching a declared field type against an argument type.
void checker_rules::unifyEnumType(const Type* declared, const Type* actual, const EnumInfo& info,
                          std::vector<std::unique_ptr<Type>>& bound) {
    if (!declared || !actual || actual->getKind() == Type::Kind::UNKNOWN) return;
    for (size_t i = 0; i < info.typeParameters.size(); ++i) {
        if (declared->getName() == info.typeParameters[i] &&
            (declared->getKind() == Type::Kind::VARIABLE || declared->getKind() == Type::Kind::CLASS ||
             declared->getKind() == Type::Kind::BASIC)) {
            if (!bound[i]) bound[i] = const_cast<Type*>(actual)->clone();
            return;
        }
    }
    if (auto* generic = dynamic_cast<const GenericType*>(declared)) {
        std::string templateName;
        std::vector<std::unique_ptr<Type>> actualArgs;
        if (actual->getKind() == Type::Kind::CLASS &&
            templateInstanceArguments(actual->getName(), &templateName, &actualArgs) &&
            generic->baseType && templateName == generic->baseType->getName()) {
            for (size_t i = 0; i < generic->typeArguments.size() && i < actualArgs.size(); ++i) {
                unifyEnumType(generic->typeArguments[i].get(), actualArgs[i].get(), info, bound);
            }
        }
        return;
    }
    if (auto* array = dynamic_cast<const ArrayType*>(declared)) {
        if (auto* actualArray = dynamic_cast<const ArrayType*>(actual)) {
            unifyEnumType(array->elementType.get(), actualArray->elementType.get(), info, bound);
        }
    }
}

void TypeChecker::coerceToInterface(std::unique_ptr<ASTNode>& slot, const Type* target) {
    if (!slot || !isInterfaceType(target)) return;
    auto valueType = stripBorrow(slot->getType());
    if (valueType->getKind() != Type::Kind::CLASS || valueType->getName() == target->getName()) return;
    if (isInterfaceType(valueType.get())) {
        reportError("Type error: a '" + typeDisplayName(valueType.get()) + "' value is not a '" + target->getName() + "'");
        return;
    }
    if (!implementsInterface(valueType.get(), target->getName())) {
        reportError("Type error: '" + typeDisplayName(valueType.get()) + "' does not implement interface '" +
                    target->getName() + "'");
        return;
    }
    auto wrap = std::make_unique<InterfaceWrapNode>();
    wrap->line = slot->line;
    wrap->className = valueType->getName();
    wrap->interfaceName = target->getName();
    wrap->expression = std::move(slot);
    slot = std::move(wrap);
}

void TypeChecker::checkTemplateBounds(const std::string& templateName, const std::vector<const Type*>& arguments) {
    auto* symbol = dynamic_cast<TemplateSymbol*>(tessera::currentSession().codegen().symbolTable.lookup(templateName));
    if (!symbol) return;
    for (size_t i = 0; i < symbol->templateParams.size() && i < arguments.size(); ++i) {
        const auto& param = symbol->templateParams[i];
        const Type* argument = arguments[i];
        if (!argument || argument->getKind() == Type::Kind::UNKNOWN) continue;
        for (const auto& bound : param.bounds) {
            if (!findInterface(bound)) {
                reportError("Type error: bound '" + bound + "' of " + templateName + "'s parameter " + param.name +
                            " is not an interface");
                continue;
            }
            if (!implementsInterface(argument, bound)) {
                reportError("Type error: " + templateName + "<...> needs its parameter " + param.name + " to implement '" +
                            bound + "', but '" + typeDisplayName(argument) + "' does not");
            }
        }
    }
}

// The class a template instance (`Box$Int`) was made from, or the class itself.
static std::string declaredClassName(const std::string& className) {
    std::string templateName;
    if (templateInstanceArguments(className, &templateName, nullptr)) return templateName;
    return className;
}

CallReport TypeChecker::callReport() {
    auto& table = tessera::currentSession().codegen().symbolTable;
    CallReport report;
    // A template body is checked by the syntactic pass and again in each instance: report a call's
    // error once. The message carries the call's location, so equal errors at other calls stay.
    report.error = [this](const std::string& message) {
        if (reportedCallErrors.insert(message).second) reportError(message);
        else ++errorCount;
    };
    report.isShadowed = [&table](const std::string& id) {
        Symbol* visible = table.lookup(id);
        return visible && visible != table.lookupGlobal(id);
    };
    return report;
}

bool TypeChecker::expandArguments(std::vector<std::unique_ptr<ASTNode>>& args, CallTarget kind, const std::string& owner,
                                  const std::string& name, int line, ASTNode* receiver) {
    return expandCallArguments(args, kind, owner, name, line > 0 ? line : currentLine, callReport(), receiver);
}

void TypeChecker::contextualizeInteger(ASTNode* node, const Type* expected) {
    if (!node || !expected || !fixedIntegerWidth(expected->getName())) return;
    if (auto* branch = dynamic_cast<IfStatementNode*>(node)) {
        for (auto* block : {branch->thenBlock.get(), branch->elseBlock.get()}) {
            if (block && !block->statements.empty()) contextualizeInteger(block->statements.back().get(), expected);
        }
        return;
    }
    bool negative = false;
    if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) {
        if (unary->op != "-" && unary->op != "+" && unary->op != "~") return;
        negative = unary->op == "-";
        node = unary->expression.get();
    }
    if (auto* literal = dynamic_cast<ValueNode*>(node)) {
        if (!literal->setIntegerType(*expected, negative)) {
            DiagnosticScope diagnostic(currentLine, currentColumn, *literal);
            reportError("Integer literal " + std::string(negative ? "-" : "") + literal->value +
                        " out of range for " + expected->getName());
        }
    } else if (auto* binary = dynamic_cast<BinaryExpressionNode*>(node)) {
        if (!call_resolution::contextualIntegerOperator(binary->op)) return;
        contextualizeInteger(binary->left.get(), expected);
        if (binary->op != "<<" && binary->op != ">>") contextualizeInteger(binary->right.get(), expected);
        binary->type.reset();
    }
}

void TypeChecker::visitExpecting(ASTNode* node, const Type* expected) {
    contextualizeInteger(node, expected);
    if (!node) return;
    const Type* saved = expectedType;
    expectedType = expected;
    node->accept(*this);
    expectedType = saved;
    if (isStructClassType(expected) && !isInterfaceType(expected)) {
        auto actual = node->getType();
        if (isStructClassType(actual.get()) && actual->getName() != expected->getName())
            reportError("Type error: cannot implicitly convert struct " + actual->getName() + " to " + expected->getName());
    }
}

void TypeChecker::visit(EnumDeclarationNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    reportError("Type error: enum '" + node.name + "' must be declared at the top level");
}

void TypeChecker::visit(EnumConstructNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    const Type* expected = expectedType;
    expectedType = nullptr;
    if (hasNamedArguments(node.arguments)) {
        reportError("Type error: the fields of " + node.enumName + "." + node.variantName + " are given in order; "
                    "named arguments are not supported here");
        return;
    }
    const EnumInfo* info = findEnum(node.enumName);
    const EnumVariantInfo* variant = info ? info->variant(node.variantName) : nullptr;
    if (!info || !variant) {
        reportError("Type error: '" + node.enumName + "' has no variant '" + node.variantName + "'");
        return;
    }
    const std::string display = info->name + "." + variant->name;
    if (node.arguments.size() != variant->fieldTypes.size()) {
        reportError("Type error: " + display + " takes " + std::to_string(variant->fieldTypes.size()) +
                    " value(s), got " + std::to_string(node.arguments.size()));
        for (auto& a : node.arguments) if (a) a->accept(*this);
        return;
    }
    const bool generic = !info->typeParameters.empty();
    if (generic && !node.typeArguments.empty() && node.typeArguments.size() != info->typeParameters.size()) {
        reportError("Type error: enum '" + info->name + "' takes " + std::to_string(info->typeParameters.size()) +
                    " type argument(s)");
        return;
    }
    if (generic && node.typeArguments.empty() && expected) {
        std::vector<std::unique_ptr<Type>> expectedArgs;
        if (enumOfType(expected, &expectedArgs) == info) node.typeArguments = std::move(expectedArgs);
    }
    // A generic variant built without type arguments (`Nil` in `Cons(1, Nil)`) takes them from this
    // node's field types, so it is checked after the other arguments have fixed them.
    auto isDeferred = [&](ASTNode* argument) {
        auto* inner = dynamic_cast<EnumConstructNode*>(argument);
        const EnumInfo* innerInfo = inner ? findEnum(inner->enumName) : nullptr;
        return generic && node.typeArguments.empty() && inner && inner->typeArguments.empty() && !inner->type &&
               innerInfo && !innerInfo->typeParameters.empty();
    };
    std::vector<bool> deferred(node.arguments.size(), false);
    auto visitArgument = [&](size_t i) {
        std::unique_ptr<Type> fieldType;
        if (!generic || !node.typeArguments.empty()) {
            fieldType = substituteEnumTypeParameters(variant->fieldTypes[i].get(), *info, node.typeArguments);
        }
        visitExpecting(node.arguments[i].get(), fieldType.get());
        coerceToInterface(node.arguments[i], fieldType.get());
        if (fieldType) narrowToFloatTarget(fieldType.get(), node.arguments[i].get());
    };
    for (size_t i = 0; i < node.arguments.size(); ++i) {
        deferred[i] = isDeferred(node.arguments[i].get());
        if (!deferred[i]) visitArgument(i);
    }
    if (generic && node.typeArguments.empty()) {
        std::vector<std::unique_ptr<Type>> bound(info->typeParameters.size());
        for (size_t i = 0; i < node.arguments.size(); ++i) {
            if (deferred[i]) continue;
            auto argType = node.arguments[i] ? node.arguments[i]->getType() : nullptr;
            unifyEnumType(variant->fieldTypes[i].get(), argType.get(), *info, bound);
        }
        bool allBound = true;
        for (const auto& b : bound) if (!isResolvedType(b)) allBound = false;
        if (allBound) {
            node.typeArguments = std::move(bound);
            for (size_t i = 0; i < node.arguments.size(); ++i) if (deferred[i]) visitArgument(i);
            deferred.assign(deferred.size(), false);
        }
        else {
            // The deferred arguments must then fix the type arguments themselves.
            for (size_t i = 0; i < node.arguments.size(); ++i) {
                if (!deferred[i]) continue;
                visitArgument(i);
                auto argType = node.arguments[i]->getType();
                unifyEnumType(variant->fieldTypes[i].get(), argType.get(), *info, bound);
            }
        }
        if (!allBound) {
            for (size_t i = 0; i < bound.size(); ++i) {
                if (!isResolvedType(bound[i])) {
                    if (missingInputContext()) return;
                    reportError("Type error: cannot infer type argument '" + info->typeParameters[i] + "' of " +
                                display + " here; declare the type (val x: " + info->name + "<...> = ...) or write " +
                                info->name + "<...>." + variant->name);
                    return;
                }
            }
            node.typeArguments = std::move(bound);
        }
    }
    for (size_t i = 0; i < node.arguments.size(); ++i) {
        auto fieldType = substituteEnumTypeParameters(variant->fieldTypes[i].get(), *info, node.typeArguments);
        auto argType = node.arguments[i] ? node.arguments[i]->getType() : nullptr;
        if (!isAssignableType(fieldType.get(), argType.get())) {
            reportError("Type error: " + display + " field '" + variant->fieldNames[i] + "' is '" +
                        typeDisplayName(fieldType.get()) + "', got '" + typeDisplayName(argType.get()) + "'", fieldType.get(), argType.get());
        }
    }
    node.type = std::make_unique<ClassType>(enumInstanceClass(*info, node.typeArguments));
}

void TypeChecker::visit(TryNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.expression) node.expression->accept(*this);
    auto valueType = node.expression ? node.expression->getType() : nullptr;
    std::vector<std::unique_ptr<Type>> args;
    const EnumInfo* info = enumOfType(valueType.get(), &args);
    if (!info || (info->name != "Option" && info->name != "Result")) {
        reportError("Type error: '?' needs an Option or Result value, got '" + typeDisplayName(valueType.get()) + "'");
        return;
    }
    std::vector<std::unique_ptr<Type>> returnArgs;
    const EnumInfo* returnInfo = enumOfType(currentReturnType, &returnArgs);
    if (returnInfo != info) {
        reportError("Type error: '?' on " + typeDisplayName(valueType.get()) + " needs a function that returns " +
                    (info->name == "Option" ? std::string("an Option") : std::string("a Result")) + ", not '" +
                    typeDisplayName(currentReturnType) + "'");
        return;
    }
    if (info->name == "Result" && args.size() == 2 && returnArgs.size() == 2 && !args[1]->equals(*returnArgs[1])) {
        reportError("Type error: '?' passes on the error of " + typeDisplayName(valueType.get()) +
                    ", but the function returns " + typeDisplayName(currentReturnType) + " (a different error type)");
        return;
    }
    node.functionReturnType = const_cast<Type*>(currentReturnType)->clone();
    node.type = args.empty() ? std::make_unique<UnknownType>() : args[0]->clone();
}

std::unique_ptr<PatternNode> TypeChecker::resolvePattern(ASTNode* raw, const Type* valueType) {
    auto pattern = std::make_unique<PatternNode>();
    pattern->line = raw ? raw->line : 0;
    pattern->valueType = valueType ? const_cast<Type*>(valueType)->clone() : std::make_unique<UnknownType>();
    if (!raw || dynamic_cast<UnitNode*>(raw)) return pattern;  // `_`
    if (auto* resolved = dynamic_cast<PatternNode*>(raw)) return std::make_unique<PatternNode>(*resolved);

    std::vector<std::unique_ptr<Type>> enumArgs;
    const EnumInfo* info = enumOfType(valueType, &enumArgs);

    // The variant a pattern names, and its sub-patterns.
    std::string enumName, variantName;
    std::vector<ASTNode*> subpatterns;
    bool hasArguments = false;
    if (auto* id = dynamic_cast<IdentifierNode*>(raw)) {
        const auto dot = id->value.find('.');
        if (dot != std::string::npos) { enumName = id->value.substr(0, dot); variantName = id->value.substr(dot + 1); }
        else if (info && info->variant(id->value)) variantName = id->value;
        else if (info) {
            // A variant of some other enum is a mistake, not a new variable.
            std::string owner;
            if (const EnumInfo* otherEnum = enumDeclaringVariant(id->value)) owner = otherEnum->name;
            if (!owner.empty()) {
                reportError("Type error: pattern '" + id->value + "' is a variant of enum '" + owner +
                            "', but the matched value is '" + typeDisplayName(valueType) + "'");
                return pattern;
            }
            pattern->kind = PatternNode::Kind::Binding;
            pattern->name = id->value;
            return pattern;
        }
        else {
            // Not an enum: an existing name compares with its value, a new name binds the value.
            if (tessera::currentSession().codegen().symbolTable.lookup(id->value)) {
                pattern->kind = PatternNode::Kind::Literal;
                pattern->literal = raw->clone();
                pattern->literal->accept(*this);
            }
            else {
                pattern->kind = PatternNode::Kind::Binding;
                pattern->name = id->value;
            }
            return pattern;
        }
    }
    else if (auto* access = dynamic_cast<AccessFieldNode*>(raw)) {
        auto* base = dynamic_cast<IdentifierNode*>(access->base.get());
        auto* field = dynamic_cast<IdentifierNode*>(access->field.get());
        if (base && field) { enumName = base->value; variantName = field->value; }
    }
    else if (auto* call = dynamic_cast<FunctionCallNode*>(raw)) {
        variantName = call->functionName;
        hasArguments = true;
        for (auto& a : call->arguments) subpatterns.push_back(a.get());
    }
    else if (auto* method = dynamic_cast<MethodCallNode*>(raw)) {
        if (auto* object = dynamic_cast<IdentifierNode*>(method->object.get())) enumName = object->value;
        variantName = method->methodName;
        hasArguments = true;
        for (auto& a : method->arguments) subpatterns.push_back(a.get());
    }
    else if (auto* construct = dynamic_cast<EnumConstructNode*>(raw)) {
        enumName = construct->enumName;
        variantName = construct->variantName;
        hasArguments = !construct->arguments.empty();
        for (auto& a : construct->arguments) subpatterns.push_back(a.get());
    }
    else if (auto* value = dynamic_cast<ValueNode*>(raw)) {
        pattern->kind = PatternNode::Kind::Literal;
        pattern->literal = raw->clone();
        auto literalType = value->getType();
        const bool isRegex = value->valueType == TokenType::REGEX_LITERAL;
        if (info) {
            reportError("Type error: a literal pattern cannot match a value of enum '" + info->name + "'");
        }
        else if (!(isRegex && valueType && valueType->isStringTy()) && !isAssignableType(valueType, literalType.get()) &&
                 !isAssignableType(literalType.get(), valueType)) {
            reportError("Type error: match case pattern type mismatch: '" + typeDisplayName(literalType.get()) +
                        "' pattern for a '" + typeDisplayName(valueType) + "' value", valueType, literalType.get());
        }
        return pattern;
    }

    if (variantName.empty()) {
        reportError("Type error: unsupported pattern in match");
        return pattern;
    }
    if (!info) {
        if (!valueType || valueType->getKind() == Type::Kind::UNKNOWN) return pattern;
        reportError("Type error: pattern '" + variantName + "' needs an enum value, but the matched value is '" +
                    typeDisplayName(valueType) + "'");
        return pattern;
    }
    if (!enumName.empty() && enumName != info->name) {
        reportError("Type error: pattern " + enumName + "." + variantName + " does not match a value of enum '" +
                    info->name + "'");
        return pattern;
    }
    const EnumVariantInfo* variant = info->variant(variantName);
    if (!variant) {
        reportError("Type error: enum '" + info->name + "' has no variant '" + variantName + "'");
        return pattern;
    }
    pattern->kind = PatternNode::Kind::Variant;
    pattern->enumInstance = valueType->getName();
    pattern->variantName = variant->name;
    pattern->tag = variant->tag;
    pattern->fieldNames = variant->storageNames;
    for (const auto& t : variant->fieldTypes) {
        pattern->fieldTypes.push_back(substituteEnumTypeParameters(t.get(), *info, enumArgs));
    }
    if (hasArguments && subpatterns.size() != variant->fieldTypes.size()) {
        reportError("Type error: pattern " + info->name + "." + variant->name + " needs " +
                    std::to_string(variant->fieldTypes.size()) + " sub-pattern(s), got " +
                    std::to_string(subpatterns.size()));
        return pattern;
    }
    for (size_t k = 0; k < subpatterns.size(); ++k) {
        pattern->subpatterns.push_back(resolvePattern(subpatterns[k], pattern->fieldTypes[k].get()));
    }
    // `Circle` without sub-patterns matches every Circle.
    while (pattern->subpatterns.size() < pattern->fieldTypes.size()) {
        auto wildcard = std::make_unique<PatternNode>();
        wildcard->valueType = pattern->fieldTypes[pattern->subpatterns.size()]->clone();
        pattern->subpatterns.push_back(std::move(wildcard));
    }
    return pattern;
}

// Pattern-matrix exhaustiveness (Maranget, "Warnings for pattern matching"). Each row is the
// sub-patterns of one unguarded case; returns a value no row matches, written as a pattern, or "".
namespace {
using PatternRow = std::vector<const PatternNode*>;

using Witness = std::vector<std::string>;

std::optional<Witness> missingValue(const std::vector<PatternRow>& rows, const std::vector<const Type*>& types) {
    if (types.empty()) {
        if (rows.empty()) return Witness{};
        return std::nullopt;
    }
    std::vector<std::unique_ptr<Type>> enumArgs;
    const EnumInfo* info = enumOfType(types[0], &enumArgs);
    std::vector<const Type*> rest(types.begin() + 1, types.end());
    auto defaultRows = [&] {
        std::vector<PatternRow> remaining;
        for (const auto& row : rows) {
            if (row[0]->isIrrefutable()) remaining.emplace_back(row.begin() + 1, row.end());
        }
        return missingValue(remaining, rest);
    };
    std::set<int> present;  // variants named in the first column
    if (info) {
        for (const auto& row : rows) if (row[0]->kind == PatternNode::Kind::Variant) present.insert(row[0]->tag);
    }
    if (!info || present.empty()) {
        // No variant is named here (or the values are not an enum; literals never cover an infinite
        // domain): only rows that accept anything in this column count.
        auto tail = defaultRows();
        if (tail) tail->insert(tail->begin(), "_");
        return tail;
    }
    for (const auto& variant : info->variants) {
        const size_t arity = variant.fieldTypes.size();
        if (!present.count(variant.tag)) {
            // A variant no row names is covered only by the rows that accept anything here.
            auto tail = defaultRows();
            if (!tail) continue;
            std::string head = variant.name;
            if (arity > 0) {
                head += "(";
                for (size_t k = 0; k < arity; ++k) head += (k ? ", _" : "_");
                head += ")";
            }
            tail->insert(tail->begin(), std::move(head));
            return tail;
        }
        std::vector<std::unique_ptr<Type>> fieldTypes;
        for (const auto& t : variant.fieldTypes) fieldTypes.push_back(substituteEnumTypeParameters(t.get(), *info, enumArgs));
        std::vector<const Type*> specializedTypes;
        for (const auto& t : fieldTypes) specializedTypes.push_back(t.get());
        specializedTypes.insert(specializedTypes.end(), rest.begin(), rest.end());
        static const PatternNode wildcard;
        std::vector<PatternRow> specialized;
        for (const auto& row : rows) {
            const PatternNode* head = row[0];
            PatternRow next;
            if (head->isIrrefutable()) {
                for (size_t k = 0; k < arity; ++k) next.push_back(&wildcard);
            }
            else if (head->kind == PatternNode::Kind::Variant && head->tag == variant.tag) {
                for (size_t k = 0; k < arity; ++k) {
                    next.push_back(k < head->subpatterns.size() && head->subpatterns[k] ? head->subpatterns[k].get() : &wildcard);
                }
            }
            else {
                continue;
            }
            next.insert(next.end(), row.begin() + 1, row.end());
            specialized.push_back(std::move(next));
        }
        auto witness = missingValue(specialized, specializedTypes);
        if (!witness) continue;
        std::string head = variant.name;
        if (arity > 0) {
            head += "(";
            for (size_t k = 0; k < arity; ++k) head += (k ? ", " : "") + witness->at(k);
            head += ")";
        }
        witness->erase(witness->begin(), witness->begin() + arity);
        witness->insert(witness->begin(), std::move(head));
        return witness;
    }
    return std::nullopt;
}
}  // namespace

void TypeChecker::visit(MatchExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    const Type* expected = expectedType;
    expectedType = nullptr;
    node.normalizeCaseData();
    if (node.expression) {
        node.expression->accept(*this);
    }
    std::unique_ptr<Type> matchType = node.expression ? stripBorrow(node.expression->getType()) : std::make_unique<UnknownType>();
    const EnumInfo* info = enumOfType(matchType.get());
    if (node.letElse && (node.cases.empty() || !node.cases[0].second)) {
        reportError("Type error: 'val Pattern = value else { ... }' is allowed only inside a block");
        return;
    }
    if (node.coalesce && !node.patternsResolved && !node.cases.empty() && !node.cases[0].first) {
        if (!info || (info->name != "Option" && info->name != "Result")) {
            reportError("Type error: '??' needs an Option or Result value on its left, got '" +
                        typeDisplayName(matchType.get()) + "'");
            return;
        }
        auto& coalesceCounter = tessera::currentSession().names.coalesce;
        const std::string bound = "__coalesce_" + std::to_string(coalesceCounter++);
        auto pattern = std::make_unique<FunctionCallNode>();
        pattern->functionName = info->name == "Option" ? "Some" : "Ok";
        pattern->arguments.push_back(std::make_unique<IdentifierNode>(bound));
        node.cases[0].first = std::move(pattern);
        node.cases[0].second = std::make_unique<IdentifierNode>(bound);
    }
    std::unique_ptr<Type> resultType;
    std::vector<PatternRow> rows;  // the unguarded patterns, for the exhaustiveness check
    auto& cg = tessera::currentSession().codegen();

    struct PendingBinding {
        size_t scope;
        std::string name;
        Initialization joined;
    };
    std::vector<PendingBinding> pending;
    for (size_t scope = 0; scope < ownershipScopes.size(); ++scope) {
        for (const auto& [name, state] : ownershipScopes[scope]) {
            if (state.initialization == Initialization::Pending)
                pending.push_back({scope, name, Initialization::Pending});
        }
    }
    bool fallsThrough = false;
    bool exhaustive = info != nullptr;
    struct ArmMove {
        size_t scope;
        std::string name;
        bool before;
        bool joined;
    };
    std::vector<ArmMove> moves;
    for (size_t scope = 0; scope < ownershipScopes.size(); ++scope)
        for (const auto& [name, state] : ownershipScopes[scope])
            if (state.owned) moves.push_back({scope, name, state.moved, state.moved});
    for (size_t i = 0; i < node.cases.size(); ++i) {
        forgetMutableShapes();
        DiagnosticScope arm(currentLine, currentColumn, node.caseLocations[i]);
        auto& casePair = node.cases[i];
        // Resolve the patterns against the matched type (once; a cloned, already resolved match keeps them).
        casePair.first = resolvePattern(casePair.first.get(), matchType.get());
        for (auto& alternative : node.alternatives[i]) alternative = resolvePattern(alternative.get(), matchType.get());
        auto* first = static_cast<PatternNode*>(casePair.first.get());

        std::vector<std::pair<std::string, const Type*>> bindings;
        first->collectBindings(bindings);
        for (auto& alternative : node.alternatives[i]) {
            std::vector<std::pair<std::string, const Type*>> other;
            static_cast<PatternNode*>(alternative.get())->collectBindings(other);
            if (!other.empty() || !bindings.empty()) {
                reportError("Type error: patterns joined with '|' cannot bind variables");
                break;
            }
        }
        std::set<std::string> seen;
        for (const auto& b : bindings) {
            if (!seen.insert(b.first).second) reportError("Type error: pattern binds '" + b.first + "' twice");
        }

        cg.symbolTable.enterScope();
        enterOwnershipScope();
        for (const auto& b : bindings) {
            std::unique_ptr<Type> boundType = b.second ? const_cast<Type*>(b.second)->clone() : std::make_unique<UnknownType>();
            bindVariable(b.first, boundType, false);
            declareOwnership(b.first, boundType);
        }
        if (node.guards[i]) {
            llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
            node.guards[i]->accept(*this);
            auto guardType = node.guards[i]->getType();
            if (guardType && guardType->getName() != "Boolean" && guardType->getName() != "Bool" &&
                isResolvedType(guardType)) {
                BasicType boolean("Boolean");
                reportError("a match guard must be a Boolean", &boolean, guardType.get());
            }
        }
        for (auto& move : moves)
            move.before = ownershipScopes[move.scope].at(move.name).moved;
        const bool diverges = statementDiverges(casePair.second.get());
        if (diverges) {
            visitExpecting(casePair.second.get(), nullptr);
        }
        else if (casePair.second) {
            visitExpecting(casePair.second.get(), expected);
            auto caseResultType = casePair.second->getType();
            if (!resultType) {
                resultType = caseResultType ? caseResultType->clone() : std::make_unique<UnknownType>();
            }
            else if (caseResultType &&
                     !caseResultType->equals(resultType) &&
                     !caseResultType->isSubtypeOf(resultType) &&
                     !resultType->isSubtypeOf(caseResultType)) {
                if (node.lenientArms) {
                    resultType = std::make_unique<BasicType>("Unit");
                }
                else {
                    reportError("match case result type mismatch", resultType.get(), caseResultType.get());
                }
            }
        }
        exitOwnershipScope();
        cg.symbolTable.exitScope();

        const auto flow = branchFlow(casePair.second.get(), loopDepth, diverges);
        if (flow.breaks) loopExitStates.back().push_back(ownershipScopes);
        for (auto& move : moves) {
            auto& moved = ownershipScopes[move.scope].at(move.name).moved;
            if (flow.joinsMoves()) move.joined |= moved;
            moved = move.before;
        }
        for (auto& binding : pending) {
            auto& status = ownershipScopes[binding.scope].at(binding.name).initialization;
            if (flow.fallsThrough) {
                binding.joined = !fallsThrough || status == binding.joined ? status : Initialization::Conditional;
            }
            status = Initialization::Pending;
        }
        fallsThrough |= flow.fallsThrough;
        if (!node.guards[i]) {
            exhaustive |= first->isIrrefutable();
            rows.push_back({first});
            for (auto& alternative : node.alternatives[i]) rows.push_back({static_cast<PatternNode*>(alternative.get())});
        }
    }
    for (const auto& move : moves)
        ownershipScopes[move.scope].at(move.name).moved |= move.joined;
    for (const auto& binding : pending) {
        ownershipScopes[binding.scope].at(binding.name).initialization =
            exhaustive || binding.joined == Initialization::Pending ? binding.joined : Initialization::Conditional;
    }
    node.patternsResolved = true;

    if (info) {
        if (auto missing = missingValue(rows, {matchType.get()})) {
            reportError("Type error: match on '" + typeDisplayName(matchType.get()) + "' is not exhaustive: " + missing->at(0) +
                        " is not handled (add a case for it or `case _ =>`)");
        }
    }

    if (!resultType && !node.cases.empty() && node.cases.front().second) {
        resultType = expected ? const_cast<Type*>(expected)->clone() : node.cases.front().second->getType();
    }
    node.type = resultType ? std::move(resultType) : std::make_unique<UnknownType>();
    forgetMutableShapes();
}

void TypeChecker::visit(RangeExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.startExpr) {
        node.startExpr->accept(*this);
    }
    if (node.endExpr) {
        node.endExpr->accept(*this);
    }
}

void TypeChecker::visit(ImportNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    (void)node;
}

void TypeChecker::visit(UnitNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    (void)node;
}

void TypeChecker::visit(CallExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.callee) {
        node.callee->accept(*this);
    }
    for (auto& arg : node.arguments) {
        if (arg) {
            arg->accept(*this);
        }
    }
    auto calleeType = node.callee ? node.callee->getType() : std::make_unique<UnknownType>();
    if (auto* functionType = dynamic_cast<FunctionType*>(calleeType.get())) {
        std::vector<std::unique_ptr<Type>> parameterTypes;
        for (const auto& parameterType : functionType->parameterTypes) {
            parameterTypes.push_back(parameterType ? parameterType->clone() : std::make_unique<UnknownType>());
        }
        checkFunctionArguments(node.arguments, parameterTypes, "call expression");
    }
    for (auto& arg : node.arguments) {
        if (isBorrowExpression(arg.get())) {
            releaseBorrow(arg.get());
        }
    }
    checkTypeResolved(node.getType(), "call expression");
}

void TypeChecker::visit(MethodCallNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (auto* op = dynamic_cast<tessmem::Operation*>(&node)) {
        if (!unsafeContextDepth) reportError("memory operation outside unsafe access");
        if ((!op->binding || op->pointer) && !op->address) {
            auto& address = op->arguments.front();
            address->accept(*this);
            auto type = address->getType();
            if (!type || (type->getName() != "ui32" && type->getName() != "ui64"))
                reportError("memory address must be ui32, ui64 or an unsigned integer literal");
        }
        if (op->write) {
            auto& value = op->arguments.back();
            BasicType expected(op->region.type);
            visitExpecting(value.get(), &expected);
            auto actual = value->getType();
            if (!actual || actual->getName() != op->region.type)
                reportError("memory write requires " + op->region.type);
        }
        return;
    }
    if (node.object) {
        node.object->accept(*this);
    }
    checkMethodCall(node);
}

void TypeChecker::checkMethodCall(MethodCallNode& node) {
    if (node.object && (node.methodName == "map" || node.methodName == "filter" || node.methodName == "flatten")) {
        auto receiver = stripBorrow(node.object->getType());
        if (auto* item = array_methods::element(receiver.get())) {
            if (node.methodName == "flatten") {
                node.type = array_methods::flattened(receiver.get());
                if (!node.arguments.empty() || !node.type) reportError("flatten() requires a nested array and no arguments");
                return;
            }
            if (node.arguments.size() != 1) {
                reportError("Array." + node.methodName + " requires one expression");
                return;
            }
            auto& body = node.arguments.front();
            ast_walk::walk(body.get(), &body, [](ASTNode* part, std::unique_ptr<ASTNode>* slot) {
                if (slot && dynamic_cast<UnitNode*>(part)) {
                    *slot = std::make_unique<IdentifierNode>(array_methods::parameter);
                    return false;
                }
                return true;
            });
            auto& table = tessera::currentSession().codegen().symbolTable;
            table.enterScope();
            enterOwnershipScope();
            auto binding = const_cast<Type*>(item)->clone();
            bindVariable(array_methods::parameter, binding, false);
            declareOwnership(array_methods::parameter, binding);
            forgetMutableShapes();
            llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
            body->accept(*this);
            auto result = body->getType();
            if (node.methodName == "filter") {
                if (item->getKind() != Type::Kind::BASIC) reportError("Array.filter requires scalar or String elements");
                if (!result || (result->getName() != "Boolean" && result->getName() != "Bool")) {
                    reportError("Array.filter predicate must return Boolean");
                }
                node.type = array_methods::arrayOf(item);
            } else if (!isResolvedType(result) || result->getName() == "Unit" || result->getName() == "Void") {
                reportError("Array.map expression must produce a value");
            } else {
                checkOwnedValueUse(body.get(), "Array.map result");
                node.type = array_methods::arrayOf(result.get());
            }
            forgetMutableShapes();
            exitOwnershipScope();
            table.exitScope();
            return;
        }
    }
    {
        auto& table = tessera::currentSession().codegen().symbolTable;
        CallTarget kind = CallTarget::None;
        std::string owner;
        auto* objectId = dynamic_cast<IdentifierNode*>(node.object.get());
        Symbol* named = objectId ? table.lookup(objectId->value) : nullptr;
        if (named && named->symbolType == SymbolType::NAMESPACE) {
            kind = CallTarget::Namespaced;
            owner = objectId->value;
        }
        else if (objectId && (objectId->value == "this" || objectId->value == "super")) {
            ClassSymbol* cls = table.getEnclosingClassSymbol();
            if (cls && objectId->value == "super") cls = table.lookupClass(cls->superClassName);
            if (cls) {
                kind = CallTarget::Method;
                owner = declaredClassName(cls->name);
            }
        }
        else if (node.object) {
            auto receiverType = stripBorrow(node.object->getType());
            // A class, or an interface (calls through it take the interface's declaration).
            if (receiverType->getKind() == Type::Kind::CLASS) {
                kind = CallTarget::Method;
                owner = isInterfaceType(receiverType.get()) ? receiverType->getName() : declaredClassName(receiverType->getName());
            }
        }
        if (node.methodName == "copy" && isMoveOnlyStruct(owner) && table.lookupClass(owner) && !table.lookupClass(owner)->methods.count("copy")) {
            reportError("Type error: cannot copy a move-only struct '" + owner + "'");
            return;
        }
        if (!expandArguments(node.arguments, kind, owner, node.methodName, node.line, node.object.get())) return;
    }
    {
        // Parameter types, when every overload of the method with this arity agrees on them.
        std::vector<std::vector<const Type*>> candidates;
        auto receiverType = node.object ? stripBorrow(node.object->getType()) : nullptr;
        if (const InterfaceInfo* iface = isInterfaceType(receiverType.get()) ? findInterface(receiverType->getName()) : nullptr) {
            const int index = iface->methodIndex(node.methodName, node.arguments.size());
            if (index < 0) {
                reportError("Type error: interface '" + iface->name + "' has no method '" + node.methodName + "' taking " +
                            std::to_string(node.arguments.size()) + " argument(s)");
                return;
            }
            const auto& method = iface->methods[static_cast<size_t>(index)];
            for (size_t i = 0; i < node.arguments.size(); ++i) {
                visitExpecting(node.arguments[i].get(), method.parameterTypes[i].get());
                coerceToInterface(node.arguments[i], method.parameterTypes[i].get());
                narrowToFloatTarget(method.parameterTypes[i].get(), node.arguments[i].get());
                auto argType = node.arguments[i]->getType();
                if (!isAssignableType(method.parameterTypes[i].get(), argType.get())) {
                    reportError("Type error: argument " + std::to_string(i + 1) + " of " + iface->name + "." + node.methodName +
                                " is '" + typeDisplayName(method.parameterTypes[i].get()) + "', got '" +
                                typeDisplayName(argType.get()) + "'");
                }
            }
            return;
        }
        if (receiverType && receiverType->getKind() == Type::Kind::CLASS) {
            candidates = methodParameterLists(receiverType->getName(), node.methodName, node.arguments.size());
        }
        for (size_t i = 0; i < node.arguments.size(); ++i) {
            if (!node.arguments[i]) continue;
            const Type* expectedArg = candidates.size() == 1 ? candidates[0][i] : nullptr;
            visitExpecting(node.arguments[i].get(), expectedArg);
            coerceToInterface(node.arguments[i], expectedArg);
            if (expectedArg && isMoveCheckedType(expectedArg))
                checkOwnedValueUse(node.arguments[i].get(), "method '" + node.methodName + "'");
        }
    }
    if (node.object) {
        auto receiverType = node.object->getType();
        if (receiverType && receiverType->getKind() == Type::Kind::CLASS) {
            narrowArgumentsToFloat(node.arguments,
                                   methodParameterLists(receiverType->getName(), node.methodName, node.arguments.size()));
        }
        if (isSetType(receiverType.get())) {
            if (!setMethodType(receiverType.get(), node.methodName, node.arguments.size())) {
                reportError("Type error: " + typeDisplayName(receiverType.get()) + " has no method '" + node.methodName +
                            "' taking " + std::to_string(node.arguments.size()) + " argument(s); available: add(x), "
                            "remove(x), discard(x), contains(x), size(), isEmpty(), clear(), copy(), elementAt(i), "
                            "union(s), intersection(s), difference(s), symmetricDifference(s), isSubset(s), "
                            "isSuperset(s), isDisjoint(s), toString()");
                return;
            }
            const std::string& m = node.methodName;
            if (m == "add" || m == "remove" || m == "discard" || m == "contains" || m == "has") {
                checkDictValue(setElementType(receiverType.get()), node.arguments[0].get(), "set element");
            }
            if (m == "union" || m == "intersection" || m == "difference" || m == "symmetricDifference" ||
                m == "isSubset" || m == "isSuperset" || m == "isDisjoint") {
                auto otherType = node.arguments[0] ? node.arguments[0]->getType() : nullptr;
                if (!isSetType(otherType.get()) || !unifyDictElementTypes(receiverType.get(), otherType.get())) {
                    reportError("Type error: " + m + "() needs a set with the same element type, got '" +
                                typeDisplayName(otherType.get()) + "'", receiverType.get(), otherType.get());
                }
            }
        }
        else if (isDictType(receiverType.get())) {
            if (node.methodName == "copy" && node.arguments.empty() && !dictCanCopy(receiverType.get())) {
                reportError("Type error: Dict.copy() requires values that can be copied independently");
                return;
            }
            if (!dictMethodType(receiverType.get(), node.methodName, node.arguments.size())) {
                reportError("Type error: " + typeDisplayName(receiverType.get()) + " has no method '" + node.methodName +
                            "' taking " + std::to_string(node.arguments.size()) + " argument(s); available: size(), "
                            "isEmpty(), contains(key), get(key), get(key, default), remove(key), keyAt(i), "
                            "valueAt(i), copy(), clear(), toString()");
                return;
            }
            const std::string& m = node.methodName;
            if (m == "contains" || m == "has" || m == "containsKey" || m == "remove" || m == "get") {
                checkDictKey(receiverType.get(), node.arguments[0].get());
            }
            if (m == "get" && node.arguments.size() == 2) {
                checkDictValue(dictValueType(receiverType.get()), node.arguments[1].get(), "default value");
            }
        }
    }
    checkTypeResolved(node.getType(), "method call");
}

static bool isIntegerLiteralText(const std::string& text) {
    size_t start = !text.empty() && (text[0] == '+' || text[0] == '-') ? 1 : 0;
    if (start >= text.size()) return false;
    for (size_t i = start; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    return true;
}

void TypeChecker::visit(IdentifierNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (specificationDepth == 0 && ghostVariables.count(node.value)) {
        reportError("Type error: the ghost variable '" + node.value + "' exists only in specifications; compiled code cannot use it");
    }
    rememberTensor(&node, nullptr);
    const auto base = node.value.substr(0, node.value.find('.'));
    if (!visitingMemberName && initializationTarget != &node) checkIdentifierUse(base);
    if (auto* state = findOwnership(base)) {
        const bool frozen = std::any_of(state->borrows.begin(), state->borrows.end(),
            [](const Borrow& b) { return dynamic_cast<const ArrayAccessNode*>(b.expression) != nullptr; });
        if (state->viewRank || frozen) {
            if (!indexedUse || indexedUse->array.get() != &node || writeTarget == indexedUse ||
                base != node.value || findShapeBinding(base) != state) {
                reportError("Type error: tensor view and its borrowed source require local read-only indexing: " + base);
            }
            else if (state->viewRank) {
                if (indexedUse->hasSlice() || indexedUse->indices.size() != state->viewRank) {
                    reportError("Type error: tensor view requires one scalar index per axis");
                }
                indexedUse->viewRank = state->viewRank;
            }
        }
    }
    auto* symbol = tessera::currentSession().codegen().symbolTable.lookup(node.value);
    if (const auto* state = findOwnership(base); state && state->tensorLifetime) {
        if (findShapeBinding(base) != state) unsafeTensorLifetimes.insert(state->tensorLifetime);
        tensorLifetimeUses[&node] = state->tensorLifetime;
    }
    if (const auto* state = findShapeBinding(node.value)) rememberTensor(&node, state->tensorShape);
    if (!symbol) {
        // A non-type template parameter substituted into an instance's body is its value's text
        // (e.g. `7`); its type comes from IdentifierNode::getType, so do not pin it to Real.
        if (isIntegerLiteralText(node.value) || node.value == "true" || node.value == "false") {
            return;
        }
        if (!visitingMemberName && node.value.find('.') == std::string::npos && node.value != "super" &&
            node.value != "this") {
            if (node.line <= 0 || node.column <= 0 ||
                undefinedNameSites.emplace(node.line, node.column, node.value).second) {
                reportError("undefined name '" + node.value + "'");
            }
            ++undefinedNameErrors;
            node.type = std::make_unique<UnknownType>();
            return;
        }
        node.type = std::make_unique<BasicType>("Real");
        return;
    }
    if (symbol->type && isResolvedType(symbol->type)) {
        if (symbol->symbolType == SymbolType::FUNCTION) {
            const auto* signature = dynamic_cast<const FunctionType*>(symbol->type.get());
            if (signature && TensorShape::hasSignature(*signature)) {
                reportError("Type error: function '" + node.value + "' has named tensor dimensions and must be called directly");
            }
            else if (auto found = tensorBorrowTargets.find(dynamic_cast<const FunctionSymbol*>(symbol));
                     found != tensorBorrowTargets.end() && found->second->contracts) {
                functionValueUses.try_emplace(found->second, currentLine, currentColumn);
            }
        }
        return;
    }
    if (symbol->symbolType == SymbolType::NAMESPACE ||
        symbol->symbolType == SymbolType::CLASS ||
        symbol->symbolType == SymbolType::FUNCTION ||
        symbol->symbolType == SymbolType::TEMPLATE) {
        return;
    }
    checkTypeResolved(node.getType(), "identifier '" + node.value + "'");
}

void TypeChecker::visit(ValueNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    checkTypeResolved(node.getType(), "value literal");
}

bool TypeChecker::missingInputContext() {
    if (!pendingMacroResult) return false;
    DiagnosticScope site(currentLine, currentColumn, *pendingMacroResult);
    if (!hasErrors()) reportError("TM_INFERENCE_CYCLE: argument needs the unresolved result type");
    return true;
}

void TypeChecker::checkTypedMacro(FunctionCallNode& node) {
    const auto name = node.functionName.substr(7);
    const auto* definition = macros::findTyped(name);
    node.type = std::make_unique<BasicType>("Unit");
    if (!definition || definition->parameters.size() != node.arguments.size()) {
        reportError("TM_TYPE: invalid signature for " + name);
        return;
    }
    auto& symbols = tessera::currentSession().codegen().symbolTable;
    std::string signature;
    std::vector<typed::Argument> inputs;
    const Type* resultContext = expectedType;
    for (size_t i = 0; i < node.arguments.size(); ++i) {
        auto& argument = node.arguments[i];
        const auto& parameter = definition->parameters[i];
        const auto relation = typed::resultDependency(*definition, parameter);
        const Type* inputContext = relation == typed::Dependency::Direct ? resultContext : nullptr;
        const bool pending = !inputContext && relation != typed::Dependency::None;
        llvm::SaveAndRestore<const FunctionCallNode*> constraint(pendingMacroResult, pending ? &node : nullptr);
        visitExpecting(argument.get(), inputContext);
        if (hasErrors()) return;
        auto type = argument->getType();
        if (!isResolvedType(type)) {
            reportError("TM_TYPE: unresolved input");
            return;
        }
        const Symbol* symbol = nullptr;
        std::optional<ctfe::Value> value;
        if (auto* id = dynamic_cast<IdentifierNode*>(argument.get())) {
            symbol = symbols.lookup(id->value);
            if (auto entry = constants.find(id->value); entry != constants.end()) value = entry->second;
        }
        auto* call = dynamic_cast<FunctionCallNode*>(argument.get());
        if (call) symbol = symbols.lookup(call->functionName);
        if (dynamic_cast<ValueNode*>(argument.get()) || (call && call->functionName == "$constexpr")) {
            try { value = ctfe::evaluate(argument.get(), constants, constantFunctions, globalConstants); }
            catch (const std::runtime_error&) {}
        }
        signature += type->getName() + ":";
        if (!value && dynamic_cast<BinaryExpressionNode*>(argument.get())) {
            bool pure = true;
            ast_walk::walk(argument.get(), nullptr, [&](ASTNode* part, std::unique_ptr<ASTNode>*) {
                if (dynamic_cast<FunctionCallNode*>(part)) pure = false;
                return pure;
            });
            if (pure) {
                try { value = ctfe::evaluate(argument.get(), constants, constantFunctions, globalConstants); }
                catch (const std::runtime_error&) {}
            }
        }
        if (value) signature += std::visit([](auto v) { return std::to_string(v); }, *value);
        else if (auto* literal = dynamic_cast<ValueNode*>(argument.get())) signature += literal->value;
        else signature += "?";
        signature += ";";
        auto shape = provenTensor(argument.get());
        inputs.push_back({std::move(type), symbol, shape, value});
    }
    try {
        if (macroStack.empty()) generatedNodes = 0;
        const auto frame = std::make_pair(name, signature);
        if (std::find(macroStack.begin(), macroStack.end(), frame) != macroStack.end()) {
            std::string path;
            for (const auto& item : macroStack) path += item.first + " -> ";
            reportError("TM_CYCLE: " + path + name);
            return;
        }
        if (macroStack.size() >= 16) {
            reportError("TM_DEPTH: exceeded 16 expansions");
            return;
        }
        macroStack.push_back(frame);
        struct Expansion {
            decltype(macroStack)& stack;
            ~Expansion() { stack.pop_back(); }
        } expansion{macroStack};
        llvm::SaveAndRestore<ctfe::Env> saveConstants(constants);
        typed::Reader rules{*definition, inputs};
        while (rules.take("require")) {
            if (rules.take("type")) {
                const auto index = rules.parameter();
                rules.expect("==");
                auto expected = rules.word();
                if (inputs[index].type->getName() != expected) {
                    DiagnosticScope site(currentLine, currentColumn, *node.arguments[index]);
                    reportError("TM_TYPE: expected " + expected);
                    return;
                }
            } else {
                auto left = rules.dimension();
                rules.expect("==");
                auto right = rules.dimension();
                if (left != right) {
                    reportError("TM_SHAPE: " + std::to_string(left) + " != " + std::to_string(right));
                    return;
                }
            }
            rules.expect(";");
        }
        if (rules.done()) {
            if (!definition->result.empty()) throw std::runtime_error("TM_RESULT_TYPE: missing yield");
            node.functionName = "$validated";
            return;
        }
        std::vector<std::string> bindings;
        symbols.enterScope();
        struct Scope {
            SymbolTable& table;
            ~Scope() { table.exitScope(); }
        } scope{symbols};
        for (size_t i = 0; i < inputs.size(); ++i) {
            const auto& input = inputs[i];
            bindings.push_back("$arg" + std::to_string(nextMacroBinding++));
            if (input.constant) constants[bindings.back()] = *input.constant;
            symbols.addSymbol(bindings.back(), std::make_unique<Symbol>(
                bindings.back(), node.arguments[i]->getType(), nullptr, false, SymbolType::VARIABLE));
        }
        auto tokens = rules.select(bindings, node.line, node.column);
        if (tokens.size() > 1024) throw std::runtime_error("TM_SIZE: expression token limit");
        auto expression = Parser(tokens).parseGeneratedExpression();
        generatedNodes += bindings.size() + 1;
        ast_walk::walk(expression.get(), nullptr, [&](ASTNode* child, std::unique_ptr<ASTNode>*) {
            if (++generatedNodes > 128) throw std::runtime_error("TM_SIZE: exceeded 128 generated nodes");
            auto* id = dynamic_cast<IdentifierNode*>(child);
            if (id && !symbols.lookup(id->value)) {
                std::string path;
                for (const auto& item : macroStack) path += item.first + " -> ";
                throw std::runtime_error("TM_UNBOUND: " + path + id->value);
            }
            return true;
        });
        visitExpecting(expression.get(), definition->result.empty() ? resultContext : nullptr);
        if (hasErrors()) return;
        auto result = expression->getType();
        if (!isResolvedType(result) || (!definition->result.empty() && definition->result != result->getName())) {
            reportError("TM_RESULT_TYPE: " + name + " expected " + definition->result);
            return;
        }
        auto block = std::make_unique<BlockNode>();
        for (size_t i = 0; i < inputs.size(); ++i) {
            auto type = node.arguments[i]->getType();
            block->statements.push_back(std::make_unique<VariableDeclarationNode>(
                bindings[i], std::move(type), std::move(node.arguments[i])));
        }
        block->statements.push_back(std::move(expression));
        block->type = result->clone();
        node.arguments.clear();
        node.arguments.push_back(std::move(block));
        node.type = std::move(result);
        node.functionName = "$expanded";
    } catch (const std::runtime_error& error) {
        reportError(error.what());
    }
}

static bool hasPipelineMethod(PipelineCallNode& stage) {
    auto receiver = stripBorrow(stage.arguments.front()->getType());
    if (!isResolvedType(receiver)) return false;
    const auto& name = stage.functionName;
    const size_t arity = stage.arguments.size() - 1;
    if (array_methods::element(receiver.get())) return name == "map" || name == "filter" || name == "flatten";
    if (isDictType(receiver.get())) return !!dictMethodType(receiver.get(), name, arity);
    if (isSetType(receiver.get())) return !!setMethodType(receiver.get(), name, arity);
    if (receiver->isStringTy()) {
        MethodCallNode probe;
        probe.object = std::move(stage.arguments.front());
        probe.methodName = name;
        auto result = probe.getType();
        stage.arguments.front() = std::move(probe.object);
        return isResolvedType(result);
    }
    if (receiver->getKind() == Type::Kind::GENERIC)
        return (receiver->getName() == "Shared" || receiver->getName() == "Weak") && name == "get";
    return receiver->getKind() == Type::Kind::CLASS &&
           hasMethodSignatures(declaredClassName(receiver->getName()), name);
}

void TypeChecker::visit(FunctionCallNode& node) {
    node.resolution.reset();
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (const auto* state = findOwnership(node.functionName); state && state->initialization != Initialization::Complete)
        checkIdentifierUse(node.functionName);
    if (node.functionName.rfind("$typed_", 0) == 0) {
        checkTypedMacro(node);
        return;
    }
    if (node.functionName == "$constexpr") {
        auto& argument = node.arguments.at(0);
        argument->accept(*this);
        node.type = argument->getType();
        if (!hasErrors()) foldRequired(argument);
        return;
    }
    if (specificationDepth == 0 && specificationFunctions.count(node.functionName)) {
        reportError("Type error: '" + node.functionName + "' is declared in '[% ... %]', so only specifications can call it");
    }
    rememberTensor(&node, nullptr);
    if (!callDepth) callNestingExceeded = false;
    if (callNestingExceeded) return;
    if (callDepth >= 256) {
        callNestingExceeded = true;
        reportError("Type error: call to '" + node.functionName +
                    "' nests too deeply (a default argument that calls its own function?)");
        return;
    }
    llvm::SaveAndRestore<int> depthGuard(callDepth, callDepth + 1);
    auto& cg = tessera::currentSession().codegen();
    auto* stage = dynamic_cast<PipelineCallNode*>(&node);
    if (stage && stage->method) return;
    if (stage) {
        node.arguments.front()->accept(*this);
        if (hasPipelineMethod(*stage)) {
            auto* symbol = cg.symbolTable.lookup(node.functionName);
            bool useFunction = symbol != nullptr;
            if (dynamic_cast<FunctionSymbol*>(symbol)) {
                std::vector<std::unique_ptr<ASTNode>> args;
                for (auto& arg : node.arguments) args.push_back(arg->clone());
                auto report = callReport();
                report.error = [](const std::string&) {};
                useFunction = expandCallArguments(args, CallTarget::Function, "", node.functionName, node.line, report) &&
                              cg.symbolTable.lookupFunction(node.functionName, call_resolution::argumentTypes(args));
            }
            if (!useFunction) {
                auto method = std::make_unique<MethodCallNode>();
                method->line = node.line;
                method->column = node.column;
                method->methodName = node.functionName;
                method->object = std::move(node.arguments.front());
                node.arguments.erase(node.arguments.begin());
                method->arguments = std::move(node.arguments);
                checkMethodCall(*method);
                stage->method = std::move(method);
                return;
            }
        }
    }
    {
        // A declared function (not a closure variable of that name), else a method of the
        // enclosing class called without `this.`.
        CallTarget kind = CallTarget::None;
        std::string owner;
        Symbol* target = cg.symbolTable.lookup(node.functionName);
        if (target && (target->symbolType == SymbolType::FUNCTION || target->symbolType == SymbolType::TEMPLATE)) {
            kind = CallTarget::Function;
        }
        else if (!target || (target->symbolType != SymbolType::VARIABLE && target->symbolType != SymbolType::FIELD)) {
            if (ClassSymbol* cls = cg.symbolTable.getEnclosingClassSymbol()) {
                const std::string className = declaredClassName(cls->name);
                if (hasMethodSignatures(className, node.functionName)) {
                    kind = CallTarget::Method;
                    owner = className;
                }
            }
        }
        if (!expandArguments(node.arguments, kind, owner, node.functionName, node.line)) return;
    }
    node.viewReduction = false;
    if (!cg.symbolTable.lookup(node.functionName) && !cg.symbolTable.getEnclosingClassSymbol() &&
        node.explicitTypeArgs.empty() &&
        ((node.functionName == "sum" && node.arguments.size() == 1) ||
         (node.functionName == "innerProduct" && node.arguments.size() == 2))) {
        bool eligible = true;
        for (auto& arg : node.arguments) {
            auto* id = dynamic_cast<IdentifierNode*>(arg.get());
            auto* state = id ? findShapeBinding(id->value) : nullptr;
            auto type = id ? id->getType() : nullptr;
            auto* tensor = TensorShape::tensor(type.get());
            if (!state || state->viewRank != 1 ||
                !tensor || tensor->typeArguments.empty() || tensor->typeArguments.front()->getName() != "Double")
                eligible = false;
        }
        if (eligible) {
            for (auto& arg : node.arguments) checkIdentifierUse(static_cast<IdentifierNode*>(arg.get())->value);
            node.viewReduction = true;
            node.type = std::make_unique<BasicType>("Real");
            return;
        }
    }
    const auto* calledSymbol = cg.symbolTable.lookup(node.functionName);
    const auto* function = dynamic_cast<const FunctionSymbol*>(calledSymbol);
    auto hints = call_resolution::parameterHints(cg.symbolTable, calledSymbol, node.arguments);
    for (size_t i = 0; i < node.arguments.size(); ++i) {
        if (!node.arguments[i] || (stage && i == 0)) continue;
        visitExpecting(node.arguments[i].get(), hints.empty() ? nullptr : hints[i].get());
    }
    if (frameTargets) frameTargets->erase(&node);
    const FunctionSymbol* target = nullptr;
    auto& resolved = node.resolution.emplace(node.functionName);
    resolved.builtinCandidate = !calledSymbol && !cg.symbolTable.getEnclosingClassSymbol();
    if (resolved.builtinCandidate && node.functionName == "extent") {
        checkContractExtent(node);
        return;
    }
    if (function) {
        target = cg.symbolTable.lookupFunction(node.functionName, call_resolution::argumentTypes(node.arguments));
        if (!target) {
            reportError("Type error: no matching overload for '" + node.functionName + "' with " +
                        std::to_string(node.arguments.size()) + " argument(s)");
            return;
        }
        auto& signature = checkedSignatures[target];
        if (!signature) signature = std::make_shared<FunctionType>(static_cast<const FunctionType&>(*target->type));
        resolved.signature = signature;
        resolved.shaped = TensorShape::hasSignature(*signature);
    }
    const auto& parameterTypes = resolved.signature ? resolved.signature->parameterTypes : hints;
    for (size_t i = 0; i < node.arguments.size() && i < parameterTypes.size(); ++i) {
        coerceToInterface(node.arguments[i], parameterTypes[i].get());
    }
    const bool fixedTarget = fixedIntegerWidth(node.functionName) != 0;
    if (fixedTarget || node.functionName == "Int" || node.functionName == "Long") {
        auto actual = node.arguments.size() == 1 ? node.arguments[0]->getType() : nullptr;
        if (fixedTarget || (actual && fixedIntegerWidth(actual->getName()))) {
            node.type = std::make_unique<BasicType>(node.functionName);
            if (!actual || !actual->isIntegerTy()) reportError(node.functionName + " requires one integer argument");
            else contextualizeInteger(node.arguments[0].get(), node.type.get());
            return;
        }
    }
    if ((node.functionName == "Int" || node.functionName == "Char") && cg.symbolTable.lookupClass(node.functionName)) {
        const std::string source = node.functionName == "Int" ? "Char" : "Int";
        auto actual = node.arguments.size() == 1 ? node.arguments.front()->getType() : nullptr;
        if (!actual || !actual->isBasicType() || actual->getName() != source) {
            reportError("Type error: " + node.functionName + " requires one " + source + " argument");
        }
        node.type = std::make_unique<BasicType>(node.functionName);
        return;
    }
    if (!calledSymbol && node.arguments.size() == 1 &&
        (node.functionName == "sqrt" || node.functionName == "exp" ||
         node.functionName == "ln" || node.functionName == "tanh")) {
        auto source = provenTensor(node.arguments.front().get());
        if (source) {
            rememberTensor(&node, source);
            tensorBorrowCalls[&node] = nullptr;
        }
    }
    if ((node.functionName == "transpose" || node.functionName == "adjoint") &&
        !calledSymbol && node.arguments.size() == 1) {
        auto source = provenTensor(node.arguments.front().get());
        auto* matrix = TensorShape::tensor(source.get());
        if (matrix && TensorShape::rank(*matrix) == 2) {
            auto shape = std::make_shared<GenericType>(*matrix);
            std::swap(shape->typeArguments[1], shape->typeArguments[2]);
            rememberTensor(&node, shape);
        }
    }
    if (node.functionName == "reshape" && !calledSymbol) {
        node.type = tensorBuiltinType(node);
        if (!node.type) {
            reportError("Type error: reshape expects a tensor and positive literal dimensions");
            return;
        }
        rememberTensor(&node, node.type->clone());
        tensorBorrowCalls[&node] = nullptr;
    }
    if (node.functionName == "mmContiguous" && !calledSymbol) {
        node.type = tensorBuiltinType(node);
        if (!node.type) {
            reportError("Type error: mmContiguous expects two Double matrices");
            return;
        }
        auto lhs = provenTensor(node.arguments[0].get());
        auto rhs = provenTensor(node.arguments[1].get());
        auto* a = TensorShape::tensor(lhs.get());
        auto* b = TensorShape::tensor(rhs.get());
        if (a && b && TensorShape::rank(*a) == 2 && TensorShape::rank(*b) == 2) {
            auto k = TensorShape::literal(a->typeArguments[2].get());
            auto l = TensorShape::literal(b->typeArguments[1].get());
            if (k && l && k != l) reportError("Type error: mmContiguous inner dimensions differ");
            auto result = std::make_shared<GenericType>(*a);
            result->typeArguments[2] = b->typeArguments[2]->clone();
            rememberTensor(&node, std::move(result));
        }
        tensorBorrowCalls[&node] = nullptr;
    }
    if (node.functionName == "gpuKernel" && !calledSymbol) {
        const auto error = validateGpuKernel(node);
        if (!error.empty()) {
            reportError("Type error: gpuKernel " + error);
            return;
        }
        node.type = node.arguments.front()->getType();
        auto actual = provenTensor(node.arguments.front().get());
        rememberTensor(&node, actual);
        tensorBorrowCalls[&node] = nullptr;
    }
    if (node.functionName == "addAxis" && !calledSymbol) {
        auto* axis = node.arguments.size() == 3 ? dynamic_cast<ValueNode*>(node.arguments[2].get()) : nullptr;
        auto left = axis ? node.arguments[0]->getType() : nullptr;
        auto right = axis ? node.arguments[1]->getType() : nullptr;
        auto* matrix = TensorShape::tensor(left.get());
        auto* bias = TensorShape::tensor(right.get());
        if (!axis || axis->valueType != TokenType::INTEGER_LITERAL || (axis->value != "0" && axis->value != "1")) {
            reportError("Type error: addAxis(matrix, bias, axis) requires literal axis 0 or 1");
        }
        else if (!matrix || !bias || left->getName() != "Tensor" || right->getName() != "Tensor" ||
                 TensorShape::rank(*matrix) != 2 || TensorShape::rank(*bias) != 1 ||
                 !matrix->typeArguments[0]->equals(*bias->typeArguments[0])) {
            reportError("Type error: addAxis requires a matrix and vector of the same element type");
        }
        else {
            auto actual = provenTensor(node.arguments[0].get());
            auto other = provenTensor(node.arguments[1].get());
            if (actual && other) {
                auto a = TensorShape::literal(TensorShape::tensor(actual.get())->typeArguments[axis->value == "0" ? 1 : 2].get());
                auto b = TensorShape::literal(TensorShape::tensor(other.get())->typeArguments[1].get());
                if (a && b && a != b) reportError("Type error: addAxis bias length mismatch on axis " + axis->value);
            }
            rememberTensor(&node, actual);
            tensorBorrowCalls[&node] = nullptr;
        }
    }
    const bool hasLifetimeArg = std::any_of(node.arguments.begin(), node.arguments.end(), [&](const auto& arg) {
        if (tensorLifetimeUses.count(arg.get())) return true;
        const auto* prefix = dynamic_cast<const PrefixExpressionNode*>(arg.get());
        return prefix && tensorLifetimeUses.count(prefix->expression.get());
    });
    if (target) {
        const auto found = tensorBorrowTargets.find(target);
        const auto* declaration = found == tensorBorrowTargets.end() ? nullptr : found->second;
        if (resolved.shaped) checkTensorCall(node, *resolved.signature, declaration);
        else if (declaration) dispatch::bind(node, declaration);
        if ((frameTargets || hasLifetimeArg) && cg.symbolTable.functionOverloads(node.functionName).size() == 1) {
            if (frameTargets && declaration) (*frameTargets)[&node] = declaration;
            if (hasLifetimeArg) tensorBorrowCalls[&node] = target;
        }
    }
    else if (hasLifetimeArg && !calledSymbol &&
             (node.functionName == "clone" || node.functionName == "sum" || node.functionName == "mean" ||
              node.functionName == "norm" || node.functionName == "zerosLike" || node.functionName == "onesLike" ||
              node.functionName == "fullLike" || node.functionName == "argmin" || node.functionName == "argmax" ||
              node.functionName == "max" || node.functionName == "min" || node.functionName == "prod" ||
              node.functionName == "sqrt" || node.functionName == "exp" || node.functionName == "frac" ||
              node.functionName == "ln" || node.functionName == "tanh" ||
              node.functionName == "transpose" || node.functionName == "adjoint" ||
              node.functionName == "conjugate" || node.functionName == "relu" || node.functionName == "softmax" ||
              node.functionName == "fillUniform" || node.functionName == "fillNormal" ||
              node.functionName == "mse" || node.functionName == "innerProduct" ||
              node.functionName == "outerProduct" || node.functionName == "tensorProduct")) {
        tensorBorrowCalls[&node] = nullptr;
    }
    if (!parameterTypes.empty()) {
        checkFunctionArguments(node.arguments, parameterTypes, node.functionName);
    }
    if (node.functionName == "print" || node.functionName == "println") {
        for (auto& arg : node.arguments) wrapInToString(arg, *this);
    }
    if (node.functionName == "Shared" && node.arguments.size() == 1 && node.arguments[0] &&
        !dynamic_cast<FunctionType*>(calledSymbol ? calledSymbol->type.get() : nullptr)) {
        auto payload = stripBorrow(node.arguments[0]->getType());
        if (!isCopyType(payload.get())) {
            reportError("Type error: Shared<" + payload->getName() + "> cannot hold an owned value; a Shared payload "
                        "must be immutable (numbers, String, struct, enum, interface) so shared values cannot form cycles");
        }
    }
    if (const auto* tmpl = dynamic_cast<const TemplateSymbol*>(calledSymbol)) {
        resolved.templateArguments = call_resolution::templateArguments(node, *tmpl, call_resolution::argumentTypes(node.arguments));
        std::vector<const Type*> arguments;
        for (const auto& arg : resolved.templateArguments) arguments.push_back(arg.get());
        checkTemplateBounds(node.functionName, arguments);
    }
    // spawn(f): processes share nothing. The body must be a zero-argument lambda literal that
    // captures by value (its environment is copied into the child) or a named zero-argument function.
    if ((node.functionName == "spawn" || node.functionName == "threadStart") &&
        resolved.builtin.family == call_resolution::Family::Microthread) {
        const std::string fn = node.functionName;
        if (node.arguments.size() != 1) {
            reportError("Type error: " + fn + "() takes exactly one argument (a zero-argument lambda or function)");
        }
        else if (auto* lambda = dynamic_cast<LambdaExpressionNode*>(node.arguments[0].get())) {
            if (lambda->capturesByReference) {
                reportError("Type error: " + fn + "() lambda may not capture by reference ([&]); processes share nothing, capture by value with [=]");
            }
            if (!lambda->arguments.empty()) {
                reportError("Type error: " + fn + "() lambda must take no parameters; capture its inputs instead");
            }
        }
        else if (auto* ident = dynamic_cast<IdentifierNode*>(node.arguments[0].get())) {
            auto* symbol = cg.symbolTable.lookup(ident->value);
            auto* fnType = symbol ? dynamic_cast<FunctionType*>(symbol->type.get()) : nullptr;
            if (!symbol || symbol->symbolType != SymbolType::FUNCTION || !fnType) {
                reportError("Type error: " + fn + "() expects a lambda literal or the name of a function, not '" + ident->value + "'");
            }
            else if (!fnType->parameterTypes.empty()) {
                reportError("Type error: " + fn + "() function '" + ident->value + "' must take no parameters");
            }
        }
        else {
            reportError("Type error: " + fn + "() expects a lambda literal or the name of a function");
        }
    }
    if (node.functionName == "free" && node.arguments.size() == 1) {
        const std::string name = identifierName(node.arguments[0].get());
        if (name.empty()) {
            reportError("Type error: free() requires a named owned value");
        }
        else {
            auto* state = findOwnership(name);
            if (!state || !state->owned) {
                reportError("Type error: free() requires an owned value");
            }
            else {
                markMoved(name);
            }
        }
    }
    for (auto& arg : node.arguments) {
        if (isBorrowExpression(arg.get())) {
            releaseBorrow(arg.get());
        }
    }
    checkTypeResolved(node.getType(), "function call '" + node.functionName + "'");
}

void TypeChecker::visit(ArrayAccessNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto* previous = indexedUse;
    indexedUse = &node;
    if (node.array) node.array->accept(*this);
    indexedUse = previous;
    if (node.index) {
        node.index->accept(*this);
    }
    for (auto& spec : node.indices) {
        if (!spec) continue;
        if (spec->index) spec->index->accept(*this);
        if (spec->start) spec->start->accept(*this);
        if (spec->end) spec->end->accept(*this);
        if (spec->step) spec->step->accept(*this);
    }
    if (node.array) {
        auto containerType = node.array->getType();
        if (isDictType(containerType.get())) {
            ASTNode* keyExpr = node.index ? node.index.get()
                : (!node.indices.empty() && node.indices[0] ? node.indices[0]->index.get() : nullptr);
            if (node.indices.size() > 1 || !keyExpr) {
                reportError("Type error: a dictionary is indexed by exactly one key: d[key]");
                return;
            }
            checkDictKey(containerType.get(), keyExpr);
            return;
        }
    }
    checkTypeResolved(node.getType(), "array access");
}

void TypeChecker::checkDictKey(const Type* dictType, ASTNode* keyExpr) {
    const Type* keyType = dictKeyType(dictType);
    auto actual = keyExpr ? keyExpr->getType() : nullptr;
    if (!keyType || !isResolvedType(actual)) {
        return;
    }
    auto unified = unifyDictElementTypes(keyType, actual.get());
    if (!unified || !unified->equals(*keyType)) {
        reportError("Type error: dictionary key of type '" + typeDisplayName(actual.get()) +
                    "' does not match the key type of " + typeDisplayName(dictType), keyType, actual.get());
    }
}

void TypeChecker::checkDictValue(const Type* valueType, ASTNode* valueExpr, const std::string& context) {
    auto actual = valueExpr ? valueExpr->getType() : nullptr;
    if (!valueType || !isResolvedType(actual)) {
        return;
    }
    auto unified = unifyDictElementTypes(valueType, actual.get());
    if (!unified || !unified->equals(*valueType)) {
        reportError("Type error: " + context + " of type '" + typeDisplayName(actual.get()) +
                    "' does not fit the " + (context.rfind("set", 0) == 0 ? "set element" : "dictionary value") +
                    " type '" + typeDisplayName(valueType) + "'", valueType, actual.get());
    }
}

std::string TypeChecker::typeDisplayName(const Type* type) {
    if (!type) return "?";
    if (auto* generic = dynamic_cast<const GenericType*>(type)) {
        std::string text = generic->getName();
        const bool squareBrackets = text == "Vector" || text == "Array";
        text += squareBrackets ? "[" : "<";
        for (size_t i = 0; i < generic->typeArguments.size(); ++i) {
            if (i > 0) text += ", ";
            text += typeDisplayName(generic->typeArguments[i].get());
        }
        text += squareBrackets ? "]" : ">";
        return text;
    }
    if (auto* array = dynamic_cast<const ArrayType*>(type)) {
        return "Array[" + typeDisplayName(array->elementType.get()) + "]";
    }
    // A template instance class (`Option$Int`) reads as the type it was written as (`Option<Int>`).
    std::string templateName;
    std::vector<std::unique_ptr<Type>> arguments;
    if (type->getKind() == Type::Kind::CLASS && templateInstanceArguments(type->getName(), &templateName, &arguments)) {
        std::string text = templateName + "<";
        for (size_t i = 0; i < arguments.size(); ++i) text += (i ? ", " : "") + typeDisplayName(arguments[i].get());
        return text + ">";
    }
    return type->getName();
}

void TypeChecker::visit(DictLiteralNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (!node.type && (isDictType(expectedType) || isSetType(expectedType))) node.type = cloneType(expectedType);
    llvm::SaveAndRestore<const Type*> clearExpected(expectedType, nullptr);
    if (node.keys.empty() && !isDictType(node.type.get()) && !isSetType(node.type.get()) && missingInputContext()) return;
    if (isSetType(node.type.get()) || node.isSet) {
        for (auto& element : node.keys) {
            if (element) element->accept(*this);
        }
        if (isSetType(node.type.get())) {
            if (!node.isSet && !node.keys.empty()) {
                reportError("Type error: a dictionary literal cannot initialize " + typeDisplayName(node.type.get()));
                return;
            }
            const Type* elementType = setElementType(node.type.get());
            for (auto& element : node.keys) {
                checkDictValue(elementType, element.get(), "set element");
            }
            return;
        }
        if (!isSetType(node.getType().get())) {
            reportError("Type error: " + node.inferenceError());
        }
        return;
    }
    if (node.type && !isDictType(node.type.get())) {
        node.type.reset();
    }
    const bool expected = isDictType(node.type.get());
    const Type* valueType = expected ? dictValueType(node.type.get()) : nullptr;
    for (size_t i = 0; i < node.keys.size(); ++i) {
        if (expected && isDictType(valueType)) {
            if (auto* nested = dynamic_cast<DictLiteralNode*>(node.values[i].get())) {
                nested->type = cloneType(valueType);
            }
        }
        if (node.keys[i]) node.keys[i]->accept(*this);
        if (node.values[i]) {
            node.values[i]->accept(*this);
            checkOwnedValueUse(node.values[i].get(), "dictionary literal");
        }
    }
    if (expected) {
        for (size_t i = 0; i < node.keys.size(); ++i) {
            checkDictKey(node.type.get(), node.keys[i].get());
            checkDictValue(valueType, node.values[i].get(), "dictionary value");
        }
        return;
    }
    if (!isDictType(node.getType().get())) {
        reportError("Type error: " + node.inferenceError());
    }
}

void TypeChecker::visit(ArrayCreationNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    for (auto& element : node.elements) {
        if (element) {
            element->accept(*this);
        }
    }
    checkTypeResolved(node.getType(), "array creation");
}

static const Symbol* lookupClassField(ClassSymbol* owner, const std::string& name) {
    auto& table = tessera::currentSession().codegen().symbolTable;
    std::set<std::string> seen;
    while (owner && seen.insert(owner->name).second) {
        if (auto* field = owner->getField(name)) return field;
        auto param = owner->constructorParams.find(name);
        if (param != owner->constructorParams.end()) return param->second.get();
        if (owner->superClassName.empty()) break;
        owner = table.lookupClass(owner->superClassName);
    }
    return nullptr;
}

void TypeChecker::visit(AccessFieldNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto* base = dynamic_cast<IdentifierNode*>(node.base.get());
    auto* member = dynamic_cast<IdentifierNode*>(node.field.get());
    const Symbol* resolved = nullptr;
    if (base && member && (base->value == "this" || base->value == "super")) {
        auto& table = tessera::currentSession().codegen().symbolTable;
        auto* receiver = table.lookup("this");
        auto* child = receiver && receiver->type ? table.lookupClass(receiver->type->getName()) : nullptr;
        resolved = lookupClassField(child, member->value);
        if (base->value == "super") {
            auto* parent = child && !child->superClassName.empty() ? table.lookupClass(child->superClassName) : nullptr;
            auto* inherited = lookupClassField(parent, member->value);
            if (!inherited || !inherited->type) {
                reportError("Type error: no inherited field '" + member->value + "' on super");
                return;
            }
            const auto& params = parent->constructorParamOrder;
            auto param = std::find(params.begin(), params.end(), member->value);
            size_t position = param - params.begin();
            if (!resolved || !resolved->type || !resolved->type->equals(*inherited->type) ||
                resolved->isMutable != inherited->isMutable ||
                (param != params.end() && (position >= child->constructorParamOrder.size() ||
                    child->constructorParamOrder[position] != member->value))) {
                reportError("Type error: incompatible inherited field '" + member->value + "'");
                return;
            }
            base->value = "this";
        }
    }
    if (node.base) {
        node.base->accept(*this);
    }
    if (node.field) {
        const bool savedMemberName = visitingMemberName;
        visitingMemberName = true;
        node.field->accept(*this);
        visitingMemberName = savedMemberName;
        if (resolved && resolved->type) member->type = resolved->type->clone();
    }
    checkTypeResolved(node.getType(), "field access");
}

void TypeChecker::visit(ClassInstanceCreationNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (!expandArguments(node.arguments, CallTarget::Constructor, node.className, "", node.line)) return;
    if (node.className == "Tensor") {
        checkTensorConstructor(node);
        if (node.stackTensor) {
            if (allowedStackTensor != &node) {
                reportError("Type error: a stack Tensor requires a direct local binding");
            }
            if (node.arguments.size() > 1) {
                reportError("Type error: a stack Tensor accepts at most one fill value");
            }
            const auto actual = provenTensor(&node);
            const auto* tensor = TensorShape::tensor(actual.get());
            if (!tensor || std::any_of(tensor->typeArguments.begin() + 1, tensor->typeArguments.end(),
                    [](const auto& axis) { return !TensorShape::literal(axis.get()); })) {
                reportError("Type error: a stack Tensor requires compile-time dimension sizes");
            }
        }
    }
    if (!node.templateArgs.empty()) {
        std::vector<const Type*> arguments;
        for (const auto& a : node.templateArgs) arguments.push_back(a.get());
        checkTemplateBounds(node.className, arguments);
    }
    {
        auto created = node.getType();
        std::vector<std::vector<const Type*>> candidates;
        if (created && created->getKind() == Type::Kind::CLASS) {
            candidates = constructorParameterLists(created->getName(), node.arguments.size());
        }
        for (size_t i = 0; i < node.arguments.size(); ++i) {
            if (!node.arguments[i]) continue;
            visitExpecting(node.arguments[i].get(), candidates.size() == 1 ? candidates[0][i] : nullptr);
            const Type* expected = candidates.size() == 1 ? candidates[0][i] : nullptr;
            coerceToInterface(node.arguments[i], expected);
            if (expected && isMoveCheckedType(expected)) {
                if (isBorrowExpression(node.arguments[i].get()))
                    reportError("Type error: cannot store a borrow in an owning constructor field");
                else checkOwnedValueUse(node.arguments[i].get(), "constructor of '" + node.className + "'");
            }
        }
    }
    {
        auto created = node.getType();
        if (created && created->getKind() == Type::Kind::CLASS) {
            narrowArgumentsToFloat(node.arguments, constructorParameterLists(created->getName(), node.arguments.size()));
        }
    }
    checkTypeResolved(node.getType(), "class instance creation");
}

void TypeChecker::visit(ArrayCreationExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    for (auto& sizeExpr : node.sizes) {
        if (sizeExpr) {
            sizeExpr->accept(*this);
            if (dynamic_cast<IntRangeNode*>(&node)) {
                auto type = sizeExpr->getType();
                if (!type || type->getName() != "Int") reportError("Range bounds must be Int");
            }
        }
    }
    checkTypeResolved(node.getType(), "array creation expression");
}

void TypeChecker::checkFieldWrite(ASTNode* target) {
    const auto* original = target;
    auto& table = tessera::currentSession().codegen().symbolTable;
    while (target) {
        auto* access = dynamic_cast<AccessFieldNode*>(target);
        auto type = access && access->base ? stripBorrow(access->base->getType()) : nullptr;
        const Symbol* field = nullptr;
        if (type && type->getKind() == Type::Kind::CLASS) {
            const auto name = identifierName(access->field.get());
            field = lookupClassField(table.lookupClass(type->getName()), name);
        } else if (auto* id = dynamic_cast<IdentifierNode*>(target)) {
            field = table.lookup(id->value);
            if (field && field->symbolType == SymbolType::VARIABLE && !field->isMutable && target == original)
                reportError("Type error: cannot reassign immutable binding '" + id->value + "'");
        }
        if (field && field->symbolType == SymbolType::FIELD && !field->isMutable) {
            reportError("Type error: cannot assign to read-only field " + field->name);
            return;
        }
        if (!type || !isStructClassType(type.get())) break;
        target = access->base.get();
    }
}

bool TypeChecker::tryCompleteInitialization(const std::string& name) {
    auto* state = findOwnership(name);
    if (!state || state->initialization != Initialization::Pending) return false;
    state->initialization = Initialization::Complete;
    return true;
}

void TypeChecker::visit(AssignmentExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto* previous = writeTarget;
    writeTarget = node.left.get();
    if (specificationDepth > 0) {
        auto* target = dynamic_cast<IdentifierNode*>(node.left.get());
        if (!target || !ghostVariables.count(target->value)) {
            reportError("Type error: specification code can assign only its own ghost variables, not '" +
                        (target ? target->value : std::string("this target")) + "'");
        }
    }
    const auto* id = dynamic_cast<IdentifierNode*>(node.left.get());
    const auto* binding = id ? findOwnership(id->value) : nullptr;
    const bool deferredWrite = binding && binding->initialization != Initialization::Complete &&
        (node.op == "=" || node.op == "<-");
    bool initializing = false;
    if (deferredWrite) {
        if (binding->initialization == Initialization::Conditional) {
            reportError("Type error: cannot reassign immutable binding '" + id->value + "' already initialized on some paths");
        } else if (binding->declarationScope <= shapeScopeStart) {
            reportError("Type error: cannot initialize captured val '" + id->value + "' in a nested function");
        } else if (binding->declarationScope <= initializationBoundary) {
            reportError("Type error: cannot initialize outer val '" + id->value + "' in a loop or conditionally evaluated expression");
        } else {
            initializing = true;
        }
    }
    if (node.left) {
        llvm::SaveAndRestore<const ASTNode*> target(initializationTarget, deferredWrite ? node.left.get() : nullptr);
        node.left->accept(*this);
    }
    writeTarget = previous;
    if (!deferredWrite) checkFieldWrite(node.left.get());

    if (const auto reference = tensorLifetimeUses.find(node.left.get()); reference != tensorLifetimeUses.end()) {
        const auto* original = dynamic_cast<const ClassInstanceCreationNode*>(reference->second);
        auto* replacement = dynamic_cast<ClassInstanceCreationNode*>(node.right.get());
        if (original && replacement && replacement->stackTensor && node.op == "=") {
            const auto name = identifierName(node.left.get());
            const auto* savedStackTensor = allowedStackTensor;
            allowedStackTensor = replacement;
            replacement->accept(*this);
            allowedStackTensor = savedStackTensor;
            const auto* binding = findShapeBinding(name);
            if (!binding || !binding->mutableBinding || !binding->borrows.empty()) {
                reportError("Type error: a stack Tensor reassignment requires an unborrowed var binding");
            }
            const auto expected = provenTensor(original);
            const auto actual = provenTensor(replacement);
            if (!TensorShape::match(expected.get(), actual.get()).empty()) {
                reportError("Type error: a stack Tensor reassignment requires the same shape and element type");
            }
            node.rebindsStackTensor = true;
            tensorLifetimeOperators.insert(&node);
            return;
        }
    }
    // `d = {...}` / `d = {}` for a Dict variable, and `d[k] = {...}` for a nested Dict value, take the
    // target's type.
    if (auto* dictLiteral = dynamic_cast<DictLiteralNode*>(node.right.get())) {
        auto leftType = node.left ? node.left->getType() : nullptr;
        if ((isDictType(leftType.get()) || isSetType(leftType.get())) && !dictLiteral->type) {
            dictLiteral->type = leftType->clone();
        }
    }
    if (node.right) {
        auto leftType = node.left ? node.left->getType() : nullptr;
        visitExpecting(node.right.get(), leftType.get());
        coerceToInterface(node.right, leftType.get());
        narrowToFloatTarget(leftType.get(), node.right.get());
        auto actual = node.right->getType();
        if (leftType && actual && (fixedIntegerWidth(leftType->getName()) || fixedIntegerWidth(actual->getName())) &&
            !isAssignableType(leftType.get(), actual.get()))
            reportError("Type error: incompatible integer assignment", leftType.get(), actual.get());
    }
    auto rightType = node.right ? node.right->getType() : std::make_unique<UnknownType>();
    if (auto* access = dynamic_cast<ArrayAccessNode*>(node.left.get())) {
        auto containerType = access->array ? access->array->getType() : nullptr;
        if (isDictType(containerType.get()) && (node.op == "=" || node.op == "<-")) {
            checkDictValue(dictValueType(containerType.get()), node.right.get(), "assigned value");
        }
    }
    if (initializing) {
        if (!tryCompleteInitialization(id->value)) {
            reportError("Type error: cannot reassign immutable binding '" + id->value + "'");
        }
        auto declared = node.left->getType();
        auto* expectedFunction = dynamic_cast<FunctionType*>(declared.get());
        auto* lambda = dynamic_cast<LambdaExpressionNode*>(node.right.get());
        if (expectedFunction && lambda && expectedFunction->parameterTypes.size() != lambda->arguments.size()) {
            reportError("Type error: lambda parameter count mismatch for '" + id->value + "'");
        } else if (invalidInitializer(declared, rightType)) {
            reportError("Type error: initializer type mismatch for '" + id->value + "'", declared.get(), rightType.get());
        }
    }
    const std::string leftName = identifierName(node.left.get());
    const std::string rightName = movedOrBorrowedIdentifier(node.right.get());
    const bool rightIsMoveChecked = rightType && isMoveCheckedType(rightType.get());
    if (rightIsMoveChecked && (isFieldPath(node.right.get()) || dynamic_cast<ArrayAccessNode*>(node.right.get()) ||
        dictionaryRead(node.right.get())))
        checkOwnedValueUse(node.right.get(), "assignment");
    if (rightIsMoveChecked && !leftName.empty() && leftName == rightName)
        reportError("Type error: cannot move '" + leftName + "' into itself");
    if (isBorrowType(rightType.get()) && (node.op == "=" || node.op == "<-")) {
        auto leftType = node.left ? node.left->getType() : nullptr;
        if (isBorrowType(leftType.get()) &&
            (leftName.empty() || ownershipScopes.empty() || ownershipScopes.back().count(leftName) == 0)) {
            reportError("Type error: cannot store a borrowed reference outside its current scope");
        }
    }
    if (!leftName.empty()) {
        changeShapeBinding(leftName, (node.op == "=" || node.op == "<-") ? node.right.get() : nullptr);
        auto leftType = node.left->getType();
        if (isRefcountHandleType(leftType.get())) {
            reportError("Type error: a " + leftType->getName() + " handle '" + leftName +
                        "' cannot be reassigned; declare a new binding instead");
        }
    }
    if (node.op == "<-") {
        if (!rightName.empty()) {
            markMoved(rightName);
        }
        if (!leftName.empty()) {
            auto* leftState = findOwnership(leftName);
            if (leftState) {
                leftState->moved = false;
            }
        }
    }
    else if (rightIsMoveChecked && !rightName.empty() && !copiesIntoTensorElements(node.left.get()) &&
             !isMoveExpression(node.right.get())) {
        reportError("Type error: ownership transfer requires '<-'");
    }
    checkTypeResolved(node.getType(), "assignment expression");
}

void TypeChecker::visit(UnaryExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.expression) {
        node.expression->accept(*this);
    }
    if (resolveOperator(node, node.op, node.customOperator, node.globalOperator, node.expression.get(), nullptr)) return;
    if (node.op == "*") {
        auto exprType = node.expression ? node.expression->getType() : std::make_unique<UnknownType>();
        if (!exprType || exprType->getKind() != Type::Kind::UNSAFE_POINTER) {
            reportError("Type error: raw pointer dereference requires unsafe pointer");
        }
        else if (unsafeContextDepth == 0) {
            reportError("Type error: raw pointer dereference requires unsafe context");
        }
    }
    checkTypeResolved(node.getType(), "unary expression");
}

void TypeChecker::visit(CastingExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.expression) {
        node.expression->accept(*this);
    }
    if (node.typeNode) {
        node.typeNode->accept(*this);
    }
    checkTypeResolved(node.getType(), "casting expression");
}

void TypeChecker::visit(PostfixExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto* savedTarget = writeTarget;
    if (node.op == "++" || node.op == "--") writeTarget = node.expression.get();
    if (node.expression) {
        node.expression->accept(*this);
    }
    if (node.op == "++" || node.op == "--") checkFieldWrite(node.expression.get());
    writeTarget = savedTarget;
    if (node.op == "++" || node.op == "--") changeShapeBinding(identifierName(node.expression.get()), nullptr);
    node.type = node.expression ? node.expression->getType() : std::make_unique<UnknownType>();
    checkTypeResolved(node.type, "postfix expression");
}

void TypeChecker::visit(PrefixExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto* savedTarget = writeTarget;
    auto* slice = dynamic_cast<ArrayAccessNode*>(node.expression.get());
    if (node.op == "++" || node.op == "--" || node.op == "&mut" ||
        (node.op == "&" && (!slice || !slice->hasSlice()))) writeTarget = node.expression.get();
    if (node.expression) {
        node.expression->accept(*this);
    }
    if (node.op == "++" || node.op == "--" || node.op == "&mut") checkFieldWrite(node.expression.get());
    writeTarget = savedTarget;
    if (slice && slice->hasSlice() && (node.op == "&" || node.op == "&mut")) {
        auto* access = slice;
        auto* id = dynamic_cast<IdentifierNode*>(access->array.get());
        auto type = access->array->getType();
        auto* tensor = TensorShape::tensor(type.get());
        auto* owner = id ? findShapeBinding(id->value) : nullptr;
        if (&node != viewInitializer || node.op != "&" || !owner || !owner->localTensor ||
            !isStrictOwnership() || !tensor || access->indices.size() > TensorShape::rank(*tensor)) {
            reportError("Type error: a read-only tensor view requires val v = &localTensor[slice] with a local val constructor in strict mode");
            return;
        }
        if (owner->addressExposed || std::any_of(owner->borrows.begin(), owner->borrows.end(),
            [](const Borrow& b) { return !dynamic_cast<const ArrayAccessNode*>(b.expression); })) {
            reportError("Type error: tensor view source already has an outstanding alias");
            return;
        }
        access->createsView = true;
        access->viewRank = TensorShape::rank(*tensor);
        for (const auto& spec : access->indices) {
            if (spec && !spec->isSlice) --access->viewRank;
        }
        markBorrowed(id->value, false, access);
        return;
    }
    const std::string sourceName = movedOrBorrowedIdentifier(&node);
    rememberTensor(&node, nullptr);
    if (node.op == "<-" || node.op == "&" || node.op == "&mut") rememberTensor(&node, provenTensor(node.expression.get()));
    if (node.op == "++" || node.op == "--") changeShapeBinding(identifierName(node.expression.get()), nullptr);
    if (node.op == "<-") {
        if (auto* id = dynamic_cast<IdentifierNode*>(node.expression.get())) {
            Symbol* source = tessera::currentSession().codegen().symbolTable.lookup(id->value);
            if (source && source->type && (source->type->getKind() == Type::Kind::BORROW ||
                                           source->type->getKind() == Type::Kind::MUTABLE_BORROW)) {
                reportError("Type error: cannot move out of the borrow '" + id->value +
                            "'; pass it on with '&' or copy it with clone(...)");
            }
        }
        if (isStrictOwnership() && (isFieldPath(node.expression.get()) || dynamic_cast<ArrayAccessNode*>(node.expression.get()) ||
            dictionaryRead(node.expression.get()))) {
            auto movedType = node.expression->getType();
            if (movedType && isMoveCheckedType(movedType.get())) {
                reportError("Type error: cannot move out of the field '" + fieldPathText(node.expression.get()) +
                            "'; borrow it with '&' or copy it with clone(...)");
            }
        }
        if (!sourceName.empty()) {
            markMoved(sourceName);
        }
    }
    else if (node.op == "&" || node.op == "&mut") {
        if (!sourceName.empty()) {
            const size_t dot = sourceName.find('.');
            const auto name = sourceName.substr(0, dot);
            const auto* binding = findShapeBinding(name);
            const bool stackTensor = binding && dynamic_cast<const ClassInstanceCreationNode*>(binding->tensorLifetime);
            if (!stackTensor && (node.op == "&mut" || unsafeContextDepth > 0)) changeShapeBinding(name, nullptr, true);
            markBorrowed(name, node.op == "&mut", &node);
        }
    }
    else if (node.op == "async" || node.op == "go") {
        // A concurrent call shares nothing with its caller: the operand must be a direct call of a
        // named function, and no argument may be a borrow (the task may outlive the borrow).
        auto* call = dynamic_cast<FunctionCallNode*>(node.expression.get());
        auto& cg = tessera::currentSession().codegen();
        auto* symbol = call ? cg.symbolTable.lookup(call->functionName) : nullptr;
        if (!call) {
            reportError("Type error: '" + node.op + "' must be followed by a function call, e.g. '" + node.op + " work(1)'");
        }
        else if (!symbol || (symbol->symbolType != SymbolType::FUNCTION && symbol->symbolType != SymbolType::TEMPLATE)) {
            reportError("Type error: '" + node.op + "' requires a call of a named function, not '" + call->functionName + "'");
        }
        else {
            for (auto& arg : call->arguments) {
                if (isBorrowExpression(arg.get(), nullptr)) {
                    reportError("Type error: '" + node.op + " " + call->functionName +
                                "(...)' cannot take a borrow; tasks share nothing, pass values");
                }
            }
        }
        node.type = node.getType();
        checkTypeResolved(node.type, "'" + node.op + "' expression");
        return;
    }
    else if (node.op == "await") {
        const bool awaitsFuture = node.expression &&
            dynamic_cast<GenericType*>(node.expression->getType().get()) &&
            node.expression->getType()->getName() == "Future";
        if (!inAsyncFunction && !awaitsFuture) {
            reportError("Type error: 'await' is only valid inside an 'async def' function");
        }
        // M8: a borrow may not be held live across an await point. After suspension another task may
        // run, so a reference into a value that could be mutated or dropped meanwhile is unsound.
        // Any &/&mut still active in scope when we await is rejected.
        for (const auto& scope : ownershipScopes) {
            for (const auto& entry : scope) {
                if (!entry.second.borrows.empty()) {
                    reportError("Type error: borrow of '" + entry.first +
                                "' is held across an 'await'; end the borrow before awaiting "
                                "(a reference cannot survive suspension)");
                }
            }
        }
    }
    node.type = node.expression ? node.expression->getType() : std::make_unique<UnknownType>();
    if (node.op == "await") {
        node.type = node.getType();
    }
    if (node.op == "&") {
        node.type = std::make_unique<BorrowType>(node.type, false);
    }
    else if (node.op == "&mut") {
        node.type = std::make_unique<BorrowType>(node.type, true);
    }
    checkTypeResolved(node.type, "prefix expression");
}

void TypeChecker::visit(AttributeNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (auto* function = dynamic_cast<FunctionDeclarationNode*>(node.target.get())) {
        if (function->isIntrinsic) {
            return;
        }
    }
    if (node.target) {
        node.target->accept(*this);
    }
}

void TypeChecker::visit(LoopControlNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (loopDepth == 0) {
        reportError(std::string("Type error: '") + (node.isBreak ? "break" : "continue") +
                    "' outside a while or for loop");
    }
}

void TypeChecker::visit(LambdaExpressionNode& node) {
    llvm::SaveAndRestore<const FunctionDeclarationNode*> current(returnFunction, nullptr);
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    if (node.capturesByReference) forgetMutableShapes(true);
    const size_t savedShapeScope = shapeScopeStart;
    shapeScopeStart = ownershipScopes.size();
    const Type* savedReturnShape = requiredReturnShape;
    requiredReturnShape = nullptr;
    const int savedLoopDepth = loopDepth;
    loopDepth = 0;
    struct RestoreLoopDepth { int& depth; int saved; ~RestoreLoopDepth() { depth = saved; } } restoreLoopDepth{loopDepth, savedLoopDepth};
    if (!node.capturesByReference && node.body) {
        std::set<std::string> captured;
        ast_walk::walk(node.body.get(), nullptr, [&](ASTNode* n, std::unique_ptr<ASTNode>*) {
            if (auto* id = dynamic_cast<IdentifierNode*>(n)) {
                const std::string root = id->value.substr(0, id->value.find('.'));
                OwnershipState* state = findOwnership(root);
                if (state && state->owned && !state->moved) captured.insert(root);
            }
            return true;
        });
        for (const auto& name : captured) {
            if (node.escapes) markMoved(name);
            else markBorrowed(name, false);
        }
    }
    cg.symbolTable.enterScope();
    enterOwnershipScope();
    for (auto& capture : node.captureVariables) {
        if (capture.empty() || capture == "&" || capture == "=") {
            continue;
        }
        if (const auto* state = findOwnership(capture); state && state->initialization != Initialization::Complete)
            checkIdentifierUse(capture);
        auto* symbol = cg.symbolTable.lookup(capture);
        if (!symbol || !symbol->type) {
            reportError("Type error: unknown lambda capture '" + capture + "'");
            continue;
        }
        bindVariable(capture, symbol->type, node.capturesByReference && symbol->isMutable);
    }
    for (auto& arg : node.arguments) {
        if (!arg) continue;
        auto* paramNode = dynamic_cast<ParameterNode*>(arg.get());
        if (!paramNode) {
            arg->accept(*this);
            continue;
        }
        if (!isResolvedType(paramNode->type)) {
            paramNode->type = std::make_unique<BasicType>("Int");
        }
        paramNode->accept(*this);
        if (containsNamedAxes(paramNode->type.get())) {
            reportError("Type error: lambda parameters cannot bind named tensor dimensions");
        }
        bindVariable(paramNode->name, paramNode->type, paramNode->type->getKind() == Type::Kind::MUTABLE_BORROW);
        declareOwnership(paramNode->name, paramNode->type);
        setShapeBinding(paramNode->name, paramNode->type.get(), nullptr, false);
    }
    if (node.body) {
        node.body->accept(*this);
    }
    exitOwnershipScope();
    cg.symbolTable.exitScope();
    shapeScopeStart = savedShapeScope;
    requiredReturnShape = savedReturnShape;
    node.type = node.getType();
}

void TypeChecker::visit(MapStatementNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    std::unique_ptr<Type> elementType = std::make_unique<UnknownType>();
    if (node.iterableExpr) {
        node.iterableExpr->accept(*this);
        elementType = collectionElementType(node.iterableExpr->getType());
    }
    cg.symbolTable.enterScope();
    enterOwnershipScope();
    bindVariable(node.variable, elementType, false);
    declareOwnership(node.variable, elementType);
    forgetMutableShapes();
    if (node.body) {
        llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
        node.body->accept(*this);
    }
    forgetMutableShapes();
    auto resolved = node.getType();
    if (!isResolvedType(resolved)) {
        std::vector<std::unique_ptr<Type>> typeArgs;
        typeArgs.push_back(std::make_unique<BasicType>("Real"));
        node.type = std::make_unique<GenericType>(std::make_unique<BasicType>("Array"), typeArgs);
    }
    exitOwnershipScope();
    cg.symbolTable.exitScope();
}

void TypeChecker::visit(PMapStatementNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    std::unique_ptr<Type> elementType = std::make_unique<UnknownType>();
    if (node.iterableExpr) {
        node.iterableExpr->accept(*this);
        elementType = collectionElementType(node.iterableExpr->getType());
    }
    if (node.backend != "cpu" && node.backend != "openmp" && node.backend != "gpu" && node.backend != "simd") {
        reportError("Type error: unsupported pmap backend '" + node.backend + "'");
    }
    // `gpu` type-checks like any other backend; it currently falls back to CPU execution at codegen
    // (no device code generator yet), which is a performance choice, not a semantic one.
    cg.symbolTable.enterScope();
    enterOwnershipScope();
    bindVariable(node.variable, elementType, false);
    declareOwnership(node.variable, elementType);
    forgetMutableShapes();
    if (node.body) {
        llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
        node.body->accept(*this);
    }
    forgetMutableShapes();
    auto resolved = node.getType();
    if (!isResolvedType(resolved)) {
        std::vector<std::unique_ptr<Type>> typeArgs;
        typeArgs.push_back(std::make_unique<BasicType>("Real"));
        node.type = std::make_unique<GenericType>(std::make_unique<BasicType>("Array"), typeArgs);
    }
    exitOwnershipScope();
    cg.symbolTable.exitScope();
}

void TypeChecker::visit(ReduceStatementNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    std::unique_ptr<Type> elementType = std::make_unique<UnknownType>();
    if (node.iterableExpr) {
        node.iterableExpr->accept(*this);
        elementType = collectionElementType(node.iterableExpr->getType());
    }
    if (node.isParallel) {
        if (node.backend != "cpu" && node.backend != "simd" && node.backend != "openmp" && node.backend != "gpu") {
            reportError("Type error: unsupported preduce backend '" + node.backend + "'");
        }
        if (node.backend == "openmp" || node.backend == "gpu") {
            reportError("Type error: preduce(" + node.backend + ") is reserved but parallel reduction lowering is not implemented yet");
        }
    }
    if (node.initialValue) node.initialValue->accept(*this);
    std::unique_ptr<Type> accType = node.initialValue ? node.initialValue->getType() : std::make_unique<UnknownType>();
    cg.symbolTable.enterScope();
    enterOwnershipScope();
    bindVariable(node.variable, elementType, false);
    declareOwnership(node.variable, elementType);
    bindVariable(node.accumulatorVariable, accType, true);
    declareOwnership(node.accumulatorVariable, accType);
    forgetMutableShapes();
    if (node.body) {
        llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
        node.body->accept(*this);
    }
    forgetMutableShapes();
    checkTypeResolved(node.getType(), "reduce statement");
    exitOwnershipScope();
    cg.symbolTable.exitScope();
}

void TypeChecker::visit(FilterStatementNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    auto& cg = tessera::currentSession().codegen();
    std::unique_ptr<Type> elementType = std::make_unique<UnknownType>();
    if (node.iterableExpr) {
        node.iterableExpr->accept(*this);
        elementType = collectionElementType(node.iterableExpr->getType());
    }
    cg.symbolTable.enterScope();
    enterOwnershipScope();
    bindVariable(node.variable, elementType, false);
    declareOwnership(node.variable, elementType);
    forgetMutableShapes();
    if (node.body) {
        llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
        node.body->accept(*this);
    }
    forgetMutableShapes();
    auto resolved = node.getType();
    if (!isResolvedType(resolved)) {
        std::vector<std::unique_ptr<Type>> typeArgs;
        typeArgs.push_back(std::make_unique<BasicType>("Real"));
        node.type = std::make_unique<GenericType>(std::make_unique<BasicType>("Array"), typeArgs);
    }
    exitOwnershipScope();
    cg.symbolTable.exitScope();
}

void TypeChecker::checkContractClause(ContractClause& clause, const std::string& kind, bool boolean) {
    if (!clause.expression) return;
    ++specificationDepth;
    clause.expression->accept(*this);
    --specificationDepth;
    auto clauseType = clause.expression->getType();
    if (!isResolvedType(clauseType)) return;
    const bool isBool = clauseType->getName() == "Boolean" || clauseType->getName() == "Bool";
    if (boolean && !isBool) {
        reportError("Type error: '" + kind + " " + clause.text + "' must be a Bool condition, not '" +
                    clauseType->getName() + "'");
    }
    if (!boolean && !clauseType->isIntegerTy()) {
        reportError("Type error: '" + kind + " " + clause.text + "' must be an integer measure, not '" +
                    clauseType->getName() + "'");
    }
}

void TypeChecker::visitLoopContracts(ASTNode& loop) {
    if (!loop.contracts) return;
    for (auto& clause : loop.contracts->invariants) checkContractClause(clause, "invariant", true);
    for (auto& clause : loop.contracts->decreases) checkContractClause(clause, "decreases", false);
}

void TypeChecker::visit(WhileStatementNode& node) {
    llvm::SaveAndRestore<size_t> boundary(initializationBoundary, ownershipScopes.size());
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    forgetMutableShapes();
    if (node.condition) {
        const LoopEntry beforeCondition(ownershipScopes, ownershipScopes.size());
        node.condition->accept(*this);
        checkTypeResolved(node.condition->getType(), "while condition");
        for (const auto& error : beforeCondition.repeatedMoveErrors(ownershipScopes, node.body.get(), "while condition"))
            reportError(error);
    }
    visitLoopContracts(node);
    if (node.body) {
        // Path-sensitivity for loops (M3). A while body that always returns runs at most once and
        // diverges on that run, so any moves it makes never reach the code after the loop — the loop
        // can only fall through when the condition is false, i.e. the body never executed. Discard
        // those moves, mirroring the diverging-if-arm handling. A non-diverging body keeps its moves
        // (a value moved in a body that can loop is conservatively treated as moved afterward).
        const auto beforeBody = ownershipScopes;
        visitLoopBody(node.body.get(), ownershipScopes.size());
        // A `break` leaves the loop with the body's moves in effect, so such a body is not diverging.
        if (statementDiverges(node.body.get()) && !containsLoopExit(node.body.get())) {
            ownershipScopes = beforeBody;
        }
    }
}

void TypeChecker::visit(ArrayLiteralNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    const Type* expected = expectedType;
    expectedType = nullptr;
    const Type* expectedElement = nullptr;
    if (auto* array = dynamic_cast<const ArrayType*>(expected)) expectedElement = array->elementType.get();
    else if (auto* generic = dynamic_cast<const GenericType*>(expected)) {
        const std::string base = generic->baseType ? generic->baseType->getName() : "";
        if ((base == "Array" || base == "Vector") && !generic->typeArguments.empty()) expectedElement = generic->typeArguments[0].get();
    }
    for (auto& element : node.elements) {
        if (element) {
            visitExpecting(element.get(), expectedElement);
            coerceToInterface(element, expectedElement);
            checkOwnedValueUse(element.get(), "array literal");
        }
    }
    if (node.elements.empty() && !expectedElement && !node.type && missingInputContext()) return;
    if (expectedElement && (node.elements.empty() || isInterfaceType(expectedElement))) {
        std::unique_ptr<Type> elementType = const_cast<Type*>(expectedElement)->clone();
        node.type = std::make_unique<ArrayType>(elementType, static_cast<int>(node.elements.size()));
    }
    checkTypeResolved(node.getType(), "array literal");
}

void TypeChecker::visit(TupleExpressionNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    // Elements are evaluated left-to-right. Returning an owned value moves it, so a value used
    // twice in one tuple (`return buffer, buffer`) is reported as a use-after-move on the second
    // occurrence; the fix is `clone(...)` or `Shared<T>`.
    for (auto& element : node.elements) {
        if (!element) continue;
        element->accept(*this);
        // A tuple is only ever a multiple-return value, so a borrow element (`return value, &value`
        // / `return owner, owner.ref`) escapes the function — reject it (memory model §6, §4.3).
        bool isMutableBorrow = false;
        if (isBorrowExpression(element.get(), &isMutableBorrow)) {
            const std::string borrowed = movedOrBorrowedIdentifier(element.get());
            reportError("Type error: reference to local '" + borrowed +
                        "' escapes as a returned value; return the value itself or clone(" +
                        borrowed + ")");
            continue;
        }
        const std::string name = movedOrBorrowedIdentifier(element.get());
        if (!name.empty()) {
            auto* state = findOwnership(name);
            if (state && state->owned) {
                markMoved(name);
            }
        }
    }
    checkTypeResolved(node.getType(), "tuple expression");
}

void TypeChecker::visit(DestructuringAssignmentNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.value) {
        node.value->accept(*this);
    }
    // Step 3 of the destructuring protocol: reject aliased destinations (`a, a = f()`).
    for (size_t i = 0; i < node.targets.size(); ++i) {
        if (node.targets[i].name == "_") continue;
        for (size_t j = i + 1; j < node.targets.size(); ++j) {
            if (node.targets[j].name == node.targets[i].name) {
                reportError("Type error: destructuring destination '" + node.targets[i].name +
                            "' is assigned more than once");
            }
        }
    }
    auto rhsType = node.value ? node.value->getType() : std::make_unique<UnknownType>();
    auto* tupleType = dynamic_cast<TupleType*>(rhsType.get());
    if (!tupleType) {
        reportError("Type error: the right-hand side of a destructuring assignment must return "
                    "multiple values");
        return;
    }
    if (tupleType->elementTypes.size() != node.targets.size()) {
        reportError("Type error: destructuring binds " + std::to_string(node.targets.size()) +
                    " names but the right-hand side returns " +
                    std::to_string(tupleType->elementTypes.size()) + " values");
    }
    for (size_t i = 0; i < node.targets.size() && i < tupleType->elementTypes.size(); ++i) {
        if (node.targets[i].name == "_") continue;
        bindVariable(node.targets[i].name, tupleType->elementTypes[i], node.targets[i].isMutable);
        declareOwnership(node.targets[i].name, tupleType->elementTypes[i]);
    }
}

void TypeChecker::visit(TemplateDeclarationNode& node) {
    DiagnosticScope diagnostic(currentLine, currentColumn, node);
    if (node.templateParams.empty() && node.typeParameters.empty()) {
        reportError("Type error: Template declaration has no type parameters");
    }
    ensureTemplateSymbol(node);
}

bool typeIsCopy(const Type* type) { return isCopyType(type); }
