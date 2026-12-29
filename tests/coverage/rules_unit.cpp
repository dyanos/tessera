#include "type_checker.h"
#include "all_ast.h"
#include "checker_rules.h"
#include "codegen.h"
#include "enums.h"
#include "enum_nodes.h"
#include <sstream>
#include <iostream>

namespace {
using namespace checker_rules;
using Ty = std::unique_ptr<Type>;

void expect(bool ok, const std::string& label) {
    if (!ok) throw std::runtime_error("type rule: " + label);
}

Ty scalar(const std::string& name) {
    return std::make_unique<BasicType>(name);
}

Ty applied(const std::string& name, const std::string& element) {
    std::vector<Ty> args;
    if (!element.empty()) args.push_back(scalar(element));
    return std::make_unique<GenericType>(scalar(name), args);
}


void incompleteTypes() {
    struct Tag final : Type {
        explicit Tag(Kind k) : Type(k, "pending") {}
        Ty clone() override { return std::make_unique<Tag>(getKind()); }
    };
    Tag tuple(Type::Kind::TUPLE);
    Tag borrow(Type::Kind::BORROW);
    BorrowType declared(scalar("Int"), false);
    expect(isCopyType(&tuple) && !canInitializeOwnershipType(&declared, &borrow), "missing type metadata");
    auto array = applied("Array", "");
    static_cast<GenericType&>(*array).typeArguments.emplace_back(nullptr);
    expect(collectionElementType(array)->getKind() == Type::Kind::UNKNOWN, "empty element slot");
    struct Pending final : ValueNode {
        Ty getType() override { return nullptr; }
    };
    std::vector<std::unique_ptr<ASTNode>> actual;
    actual.push_back(std::make_unique<Pending>());
    BasicType real("Float");
    narrowArgumentsToFloat(actual, {{&real}});
    expect(!actual.front()->getType(), "defer unknown argument");
    auto& cg = tessera::currentSession().codegen();
    cg.symbolTable.enterScope();
    ClassDeclarationNode occupied;
    occupied.name = "Occupied";
    TemplateDeclarationNode tmpl;
    auto fn = std::make_unique<FunctionDeclarationNode>();
    fn->name = occupied.name;
    tmpl.declaration = std::move(fn);
    auto collision = [&](SymbolType kind) {
        return cg.symbolTable.addSymbol(occupied.name, std::make_unique<Symbol>(
            occupied.name, nullptr, nullptr, false, kind));
    };
    expect(collision(SymbolType::VARIABLE), "install variable");
    const auto errors = cg.errorCount;
    std::ostringstream messages;
    auto* original = std::cerr.rdbuf(messages.rdbuf());
    ensureTemplateSymbol(tmpl);
    ensureClassSymbol(occupied);
    std::cerr.rdbuf(original);
    expect(cg.errorCount == errors + 2 && messages.str().find("Occupied") != std::string::npos, "symbol collision");
    cg.symbolTable.exitScope();
    cg.symbolTable.enterScope();
    expect(collision(SymbolType::TEMPLATE) && !ensureTemplateSymbol(tmpl), "missing template metadata");
    cg.symbolTable.exitScope();
}

void resultMetadata() {
    ProgramNode program;
    expect(lowerEnums(&program), "register Result");
    auto& table = tessera::currentSession().codegen().symbolTable;
    table.enterScope();
    auto symbol = std::make_unique<TemplateSymbol>();
    symbol->name = "Result";
    symbol->typeParameters = {"T", "E"};
    symbol->declaration = std::make_unique<ClassDeclarationNode>();
    expect(table.addSymbol("Result", std::move(symbol)), "result template");
    auto result = [&](bool complete) {
        std::vector<Ty> args;
        args.push_back(scalar("Int"));
        if (complete) args.push_back(scalar("String"));
        auto name = templateInstanceName("Result", args);
        table.addSymbol(name, std::make_unique<ClassSymbol>(name, nullptr, ""));
        expect(instantiateTemplateClass("Result", args) != nullptr, "cached result class");
        return std::make_unique<ClassType>(name);
    };
    TypeChecker checker;
    FunctionDeclarationNode fn;
    fn.name = "deferredErrorType";
    fn.returnType = result(false);
    fn.body = std::make_unique<BlockNode>();
    auto attempt = std::make_unique<TryNode>();
    auto* checked = attempt.get();
    attempt->expression = std::make_unique<ValueNode>();
    attempt->expression->type = result(true);
    fn.body->statements.push_back(std::move(attempt));
    auto last = std::make_unique<ValueNode>();
    last->type = fn.returnType->clone();
    fn.body->statements.push_back(std::move(last));
    fn.accept(checker);
    expect(checked->type && checked->type->getName() == "Int" && checked->functionReturnType &&
           checked->functionReturnType->equals(*fn.returnType), "deferred result error type");
    table.exitScope();
}

void helpers() {
    expect(!isTensorLikeType(nullptr) && !isI64IntegerAlias(nullptr) && !isIntegerTypeName(nullptr), "absent scalar");
    expect(!isOwnedMoveCheckedType(nullptr) && !isMoveCheckedType(nullptr), "absent move type");
    Ty axis = std::make_unique<TensorAxisType>(TensorAxisType::Form::Symbol, ":_M");
    FunctionType result({}, axis);
    ArrayType sequence(axis, 3);
    expect(containsNamedAxes(&sequence) && containsNamedAxes(&result), "nested axes");
    Ty malformed = std::make_unique<GenericType>();
    expect(!isArrayVectorType(malformed) && collectionElementType(malformed)->getKind() == Type::Kind::UNKNOWN, "no generic base");
    auto unknownArray = applied("Array", "");
    auto seq = applied("Vector", "Int");
    expect(isArrayVectorAlias(seq, unknownArray) && isArrayVectorAlias(unknownArray, seq), "deferred element");
    expect(!returnTypeMatches(applied("Future", "Int"), scalar("String")), "future versus string");
    expect(!returnTypeMatches(scalar("Tensor"), scalar("Int")), "tensor versus scalar");
    expect(!returnTypeMatches(scalar("Double"), scalar("ui8")), "fixed conversion");
    BorrowType a(scalar("Int"), false);
    BorrowType b(scalar("Double"), false);
    expect(!canInitializeOwnershipType(&a, &b), "different borrowed types");
    BoxType boxed(scalar("Int"));
    UnsafePointerType ptr(scalar("Int"));
    BasicType integer("Int");
    for (auto* t : std::vector<const Type*>{&a, &boxed, &ptr, &integer})
        expect(unwrappedOwnershipType(t)->getName() == "Int", "unwrapped type");
    auto strict = isStrictOwnership();
    setStrictOwnership(false);
    expect(isMoveCheckedType(&boxed) && !isMoveCheckedType(&integer), "relaxed move");
    setStrictOwnership(strict);
    WhileStatementNode loop;
    ForStatementNode range;
    LambdaExpressionNode lambda;
    FunctionDeclarationNode function;
    for (auto* node : std::vector<ASTNode*>{nullptr, &loop, &range, &lambda, &function})
        expect(!containsLoopExit(node), "nested control flow");
    IfStatementNode emptyIf;
    expect(!statementLeavesLoop(&emptyIf, false), "missing branch");
    TypeChecker checker;
    std::unique_ptr<ASTNode> none;
    expect(!wrapInToString(none, checker), "empty argument");
    std::vector<std::unique_ptr<ASTNode>> args;
    args.emplace_back(std::make_unique<ValueNode>("3.14", TokenType::FLOAT_LITERAL));
    expect(narrowDoubleLiteralsToFloat(args.front().get(), false), "float literal");
    args.emplace_back(nullptr);
    BasicType real("Float");
    narrowArgumentsToFloat(args, {{nullptr, &real}});
    narrowArgumentsToFloat(args, {{&real}});
    auto& cg = tessera::currentSession().codegen();
    cg.symbolTable.enterScope();
    ClassDeclarationNode declaration;
    declaration.name = "ProbeParams";
    auto* owner = ensureClassSymbol(declaration);
    owner->constructorParamOrder = {"absent", "untyped"};
    owner->constructorParams["untyped"] = nullptr;
    owner->methods["empty"] = nullptr;
    auto method = std::make_unique<FunctionSymbol>();
    method->name = "untyped";
    owner->methods["malformed"] = std::move(method);
    expect(methodParameterLists("ProbeParams", "untyped", 0).empty(), "untyped method");
    auto constructors = constructorParameterLists("ProbeParams", 2);
    expect(constructors.size() == 1 && !constructors[0][0] && !constructors[0][1], "missing constructor metadata");
    cg.symbolTable.exitScope();
}

void conversions() {
    Ty unknown = std::make_unique<UnknownType>();
    Ty parameter = std::make_unique<TypeVariableType>("T");
    Ty integer = scalar("Int");
    for (const Type* missing : {static_cast<Type*>(nullptr), unknown.get(), parameter.get()}) {
        expect(isAssignableType(missing, integer.get()) && isAssignableType(integer.get(), missing), "deferred type");
    }
    for (const auto& name : {"Int", "Natural", "Integer", "Float", "Double", "Real", "Long", "Byte",
                             "String", "Char", "Bool", "Boolean", "Nat", "ui8", "Tensor", "Unit"}) {
        auto from = scalar(name);
        expect(returnTypeMatches(from, from) && !invalidInitializer(from, from), name);
        expect(!invalidInitializer(nullptr, from) && !invalidInitializer(from, nullptr), "absent annotation");
        expect(returnTypeMatches(nullptr, from) && returnTypeMatches(from, nullptr), "inference");
        for (const auto& target : {"Double", "Float", "Real", "Long", "Int", "Char", "Bool", "Boolean", "ui8", "Nat"}) {
            auto to = scalar(target);
            if (fixedIntegerWidth(from->getName()) || fixedIntegerWidth(to->getName())) {
                expect(isAssignableType(to.get(), from.get()) == to->equals(*from), "fixed integer");
                expect(invalidInitializer(to, from) != to->equals(*from), "fixed integer initializer");
            }
            if (from->getName() == "String" || to->getName() == "ui8") {
                expect(!returnTypeMatches(to, from) || from->equals(*to), "unrelated return");
            }
        }
    }
    for (auto target : {"Float", "Double", "Long", "Int", "Real"}) {
        for (auto value : {"Int", "Double", "Long", "Real", "Float"})
            expect(isAssignableType(scalar(target).get(), scalar(value).get()), "numeric assignment");
        expect(!isAssignableType(scalar(target).get(), scalar("String").get()), "string to number");
    }
    for (auto target : {"Boolean", "Bool"}) {
        expect(!isAssignableType(scalar(target).get(), scalar("String").get()), "string to boolean");
        expect(!isAssignableType(scalar(target).get(), scalar("Long").get()), "integer to boolean");
    }
    expect(returnTypeMatches(integer, scalar("Char")), "character return");
    for (auto target : {"Double", "Real"}) {
        for (auto from : {"Int", "Float", "Double"})
            expect(returnTypeMatches(scalar(target), scalar(from)), "real return");
    }
    expect(returnTypeMatches(scalar("Nat"), integer), "natural return");
    expect(!returnTypeMatches(scalar("Nat"), scalar("Double")), "nonintegral natural");
    for (auto name : {"Array", "Vector"}) {
        auto seq = applied(name, "Int");
        expect(collectionElementType(seq)->equals(*integer), name);
        expect(returnTypeMatches(applied("Vector", "Int"), seq), "vector alias");
        expect(!returnTypeMatches(applied("Vector", "String"), seq), "different elements");
        expect(collectionElementType(applied(name, ""))->getKind() == Type::Kind::UNKNOWN, "missing element");
    }
    expect(!isArrayVectorType(nullptr), "no collection");
    expect(collectionElementType(nullptr)->getKind() == Type::Kind::UNKNOWN, "inference");
    Ty future = applied("Future", "Int");
    Ty other = applied("Future", "Float");
    expect(!returnTypeMatches(future, other) && invalidInitializer(future, other), "future mismatch");
    auto empty = applied("Future", "");
    auto missing = applied("Future", "");
    static_cast<GenericType*>(missing.get())->typeArguments.emplace_back(nullptr);
    for (auto* t : {integer.get(), empty.get(), missing.get()})
        expect(!sameFirstTypeArgument(t, future.get()) && !sameFirstTypeArgument(future.get(), t), "incomplete generic");
    expect(sameFirstTypeArgument(future.get(), future.get()), "matching generic");
    BorrowType borrow(integer, false);
    BorrowType absent;
    BoxType box;
    UnsafePointerType pointer;
    expect(!canInitializeOwnershipType(nullptr, integer.get()) &&
           !canInitializeOwnershipType(&borrow, nullptr) &&
           !canInitializeOwnershipType(&box, integer.get()), "incomplete ownership");
    expect(canInitializeOwnershipType(&borrow, &borrow) &&
           !canInitializeOwnershipType(&borrow, &absent) &&
           !canInitializeOwnershipType(&absent, &borrow), "borrow base");
    for (const Type* t : std::vector<const Type*>{nullptr, &box, &absent, &pointer})
        expect(unwrappedOwnershipType(t)->getKind() == Type::Kind::UNKNOWN, "missing base");
}

template<class Op>
void signs() {
    for (std::string sign : {"+", "-", "!"}) {
        Op op;
        op.op = sign;
        expect(!narrowDoubleLiteralsToFloat(&op, false), "missing operand");
        op.expression = std::make_unique<ValueNode>("1e2", TokenType::EXPONENTIAL_LITERAL);
        op.type = scalar("Double");
        expect(narrowDoubleLiteralsToFloat(&op, false) == (sign != "!") && op.type, "probe preserves annotation");
        expect(narrowDoubleLiteralsToFloat(&op, true) == (sign != "!"), "unary sign");
        expect(bool(op.type) == (sign == "!"), "unary cache");
    }
}

void precision() {
    signs<UnaryExpressionNode>();
    signs<PrefixExpressionNode>();
    for (std::string op : {"+", "-", "*", "/", "%"}) {
        BinaryExpressionNode b(std::make_unique<ValueNode>("1e2", TokenType::EXPONENTIAL_LITERAL),
                               op, std::make_unique<ValueNode>("2", TokenType::INTEGER_LITERAL));
        expect(narrowDoubleLiteralsToFloat(&b, false) == (op != "%"), "arithmetic probe");
        expect(!b.left->type, "probe preserves literal");
        expect(narrowDoubleLiteralsToFloat(&b, true) == (op != "%"), "arithmetic narrowing");
        if (op != "%") expect(b.left->type->isFloatTy(), "float literal");
    }
    BinaryExpressionNode expr(nullptr, "+", nullptr);
    expect(!narrowDoubleLiteralsToFloat(&expr, true), "incomplete operands");
    expr.left = std::make_unique<ValueNode>("1", TokenType::INTEGER_LITERAL);
    expect(!narrowDoubleLiteralsToFloat(&expr, false), "missing right operand");
    expr.right = std::make_unique<ValueNode>("a", TokenType::STRING_LITERAL);
    expect(!narrowDoubleLiteralsToFloat(&expr, false), "string operand");
}

void inference() {
    EnumInfo info;
    info.typeParameters = {"T", "V"};
    std::vector<Ty> bound(2);
    auto integer = scalar("Int");
    auto value = scalar("T");
    UnknownType unknown;
    unifyEnumType(nullptr, integer.get(), info, bound);
    unifyEnumType(value.get(), nullptr, info, bound);
    unifyEnumType(value.get(), &unknown, info, bound);
    unifyEnumType(applied("T", "Int").get(), integer.get(), info, bound);
    ArrayType array(value, 2);
    unifyEnumType(&array, integer.get(), info, bound);
    expect(!bound.front(), "unrelated argument");
    ArrayType actual(integer, 2);
    unifyEnumType(&array, &actual, info, bound);
    unifyEnumType(value.get(), scalar("String").get(), info, bound);
    expect(bound.front()->equals(*integer), "retain first binding");
    TypeVariableType variable("V");
    ClassType classVariable("V");
    for (const Type* t : std::vector<const Type*>{&variable, &classVariable}) {
        bound.back().reset();
        unifyEnumType(t, integer.get(), info, bound);
        expect(bound.back() && bound.back()->equals(*integer), "variable kind");
    }
    auto& table = tessera::currentSession().codegen().symbolTable;
    table.enterScope();
    auto symbol = std::make_unique<TemplateSymbol>();
    symbol->name = "RuleContainer";
    symbol->typeParameters = {"T"};
    symbol->declaration = std::make_unique<ClassDeclarationNode>();
    table.addSymbol("RuleContainer", std::move(symbol));
    std::vector<Ty> args;
    args.push_back(integer->clone());
    auto name = templateInstanceName("RuleContainer", args);
    table.addSymbol(name, std::make_unique<ClassSymbol>(name, nullptr, ""));
    expect(instantiateTemplateClass("RuleContainer", args) != nullptr, "template registration");
    ClassType instance(name);
    auto declared = applied("RuleContainer", "T");
    bound.front().reset();
    unifyEnumType(declared.get(), &unknown, info, bound);
    unifyEnumType(declared.get(), integer.get(), info, bound);
    unifyEnumType(declared.get(), &classVariable, info, bound);
    unifyEnumType(applied("Other", "T").get(), &instance, info, bound);
    GenericType incomplete;
    unifyEnumType(&incomplete, &instance, info, bound);
    expect(!bound.front(), "nonmatching class");
    unifyEnumType(declared.get(), &instance, info, bound);
    expect(bound.front() && bound.front()->equals(*integer), "nested inference");
    static_cast<GenericType&>(*declared).typeArguments.push_back(scalar("V"));
    unifyEnumType(declared.get(), &instance, info, bound);
    table.exitScope();
}
}

void testRules() {
    conversions();
    helpers();
    precision();
    inference();
    resultMetadata();
    incompleteTypes();
    tessera::currentSession().takeCodegen();
}
