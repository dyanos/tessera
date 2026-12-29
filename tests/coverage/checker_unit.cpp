#include "all_ast.h"
#include "codegen.h"
#include "type_checker.h"
#include "absolute_memory.h"
#include "lexer.h"
#include "parser.h"
#include "enums.h"
#include "macro_typed.h"
#include "intrinsics.h"

#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using T = std::unique_ptr<Type>;
using Expr = std::unique_ptr<ASTNode>;

struct Scope {
    SymbolTable& symbols = tessera::currentSession().codegen().symbolTable;
    Scope() { symbols.enterScope(); }
    ~Scope() { symbols.exitScope(); }
};

struct Diagnostics {
    std::ostringstream text;
    std::streambuf* previous = std::cerr.rdbuf(text.rdbuf());
    ~Diagnostics() { std::cerr.rdbuf(previous); }
};

void require(bool result, const std::string& test) {
    if (!result) throw std::runtime_error("type checker: " + test);
}

T basic(const std::string& name) {
    return std::make_unique<BasicType>(name);
}

T generic(const std::string& name, std::initializer_list<std::string> parameters) {
    std::vector<T> args;
    for (const auto& parameter : parameters) args.push_back(basic(parameter));
    return std::make_unique<GenericType>(basic(name), args);
}

Expr typed(T type) {
    auto node = std::make_unique<ValueNode>("1", TokenType::INTEGER_LITERAL);
    node->type = std::move(type);
    return node;
}

Expr literal(const std::string& name) {
    return typed(basic(name));
}

void diagnose(ASTNode& node, const std::string& message, const Type* expected = nullptr) {
    Scope scope;
    Diagnostics diagnostics;
    TypeChecker checker;
    checker.visitExpecting(&node, expected);
    auto output = diagnostics.text.str();
    require(message.empty() ? !checker.hasErrors() : checker.hasErrors() && output.find(message) != std::string::npos,
            "expected '" + message + "', received '" + output + "'");
}

void checkCopy() {
    require(typeIsCopy(nullptr), "unresolved copy status");
    for (auto name : {"Nat", "Complex", "Rational", "Quaternion"}) {
        ClassType type(name);
        require(typeIsCopy(&type), name);
    }
    for (auto name : {"Array", "Vector", "Map", "List", "Shared", "Weak", "Tensor", "Tensor$2", "Dict", "Set"})
        require(!typeIsCopy(generic(name, {"Int"}).get()), name);
    TupleType tuple;
    tuple.elementTypes.push_back(basic("Int"));
    require(typeIsCopy(&tuple), "scalar tuple");
    tuple.elementTypes.push_back(generic("List", {"Float"}));
    require(!typeIsCopy(&tuple), "tuple of owned list");
}

void initializers() {
    auto binding = [](T declared, T value, bool allowed) {
        VariableDeclarationNode node;
        node.isField = true;
        node.hasExplicitType = true;
        node.name = "fixture";
        node.type = std::move(declared);
        node.initializer = typed(std::move(value));
        diagnose(node, allowed ? "" : "but initialized");
    };
    for (std::string target : {"Boolean", "Bool", "Int", "Integer", "Natural", "Long", "Float", "Double", "Real", "Nat", "String"}) {
        binding(basic(target), basic(target), true);
        if (target != "String") binding(basic(target), basic("String"), false);
    }
    binding(basic("Int"), basic("Any"), true);
    binding(basic("Boolean"), basic("Bool"), true);
    binding(basic("Bool"), basic("Boolean"), true);
    for (auto target : {"Double", "Real", "Nat", "Integer", "Long", "Natural"})
        binding(basic(target), basic("Int"), true);
    for (auto target : {"Double", "Real"}) {
        binding(basic(target), basic("Float"), true);
        binding(basic(target), basic("Double"), true);
    }
    for (bool mut : {false, true}) {
        binding(std::make_unique<BorrowType>(basic("Int"), mut), std::make_unique<BorrowType>(basic("Int"), !mut), false);
        binding(std::make_unique<BorrowType>(basic("Int"), mut), std::make_unique<BorrowType>(basic("Int"), mut), true);
        binding(std::make_unique<BorrowType>(basic("Int"), mut), basic("String"), false);
    }
    binding(std::make_unique<BoxType>(basic("Int")), basic("String"), false);
    binding(std::make_unique<BoxType>(basic("Int")), basic("Int"), true);
    for (auto target : {"Shared", "Weak", "Future"})
        binding(generic(target, {"Int"}), generic(target, {"Double"}), std::string(target) != "Future");
    for (auto target : {"Array", "Vector"}) {
        binding(generic(target, {"Int"}), generic("Vector", {"Long"}), true);
        binding(generic(target, {"Int"}), generic("Array", {"Double"}), false);
        binding(generic(target, {"String"}), generic("Array", {"Int"}), false);
        binding(generic(target, {"String"}), generic("Future", {"Int"}), false);
        binding(generic(target, {"Int"}), std::make_unique<ArrayType>(basic("Int"), 3), true);
    }
    binding(generic("Tensor$2", {"Int"}), generic("Tensor", {"Int"}), true);
    VariableDeclarationNode unknown;
    unknown.name = "unset";
    diagnose(unknown, "no type and no initializer");
}

void dictionary() {
    for (bool set : {false, true}) {
        auto expected = set ? generic("Set", {"Int"}) : generic("Dict", {"Int", "Int"});
        DictLiteralNode node;
        node.isSet = set;
        node.keys.push_back(literal(set ? "String" : "Int"));
        node.values.push_back(literal("String"));
        diagnose(node, set ? "set element" : "dictionary value", expected.get());
        node.keys.front().reset();
        node.values.front().reset();
        diagnose(node, "", expected.get());
    }
    DictLiteralNode wrongKind;
    wrongKind.keys.push_back(literal("Int"));
    diagnose(wrongKind, "dictionary literal cannot initialize", generic("Set", {"Int"}).get());
    ArrayAccessNode access;
    access.array = typed(generic("Dict", {"Int", "Int"}));
    diagnose(access, "exactly one key");
    access.indices.emplace_back(nullptr);
    diagnose(access, "exactly one key");
    access.indices.emplace_back(nullptr);
    diagnose(access, "exactly one key");
    access.indices.clear();
    access.index = typed(generic("Vector", {"String"}));
    diagnose(access, "dictionary key");
}

void flow() {
    LoopControlNode control(false);
    diagnose(control, "continue");
    IfStatementNode missing;
    MatchExpressionNode noArms;
    require(!statementDiverges(&missing) && !statementDiverges(&noArms), "missing branches");
    WhileStatementNode loop;
    loop.contracts = std::make_shared<ContractClauses>();
    loop.contracts->invariants.emplace_back();
    loop.contracts->invariants.push_back({literal("Bool")});
    loop.contracts->invariants.push_back({literal("Int")});
    loop.contracts->decreases.push_back({literal("String")});
    diagnose(loop, "must be a Bool");
    loop.contracts->invariants.pop_back();
    diagnose(loop, "integer measure");
    TemplateDeclarationNode empty;
    diagnose(empty, "no type parameters");
    DestructuringAssignmentNode assignment;
    assignment.targets = {{"_"}, {"value"}};
    diagnose(assignment, "multiple values");
    auto tuple = std::make_unique<TupleType>();
    tuple->elementTypes.push_back(basic("Int"));
    assignment.value = typed(std::move(tuple));
    diagnose(assignment, "destructuring binds");
    assignment.targets.pop_back();
    diagnose(assignment, "");
}

void calls() {
    CallExpressionNode call;
    diagnose(call, "call expression");
    call.arguments.push_back(nullptr);
    call.callee = literal("Int");
    diagnose(call, "call expression");
    auto signature = std::make_unique<FunctionType>();
    signature->parameterTypes.push_back(basic("Int"));
    signature->returnType = basic("Boolean");
    call.callee = typed(std::move(signature));
    call.arguments.front() = literal("Int");
    diagnose(call, "");
    require(call.getType()->getName() == "Boolean", "function result");
    MethodCallNode flatten;
    flatten.methodName = "flatten";
    flatten.object = typed(generic("Array", {"Int"}));
    flatten.arguments.push_back(literal("Int"));
    diagnose(flatten, "flatten() requires");
    TryNode attempt;
    diagnose(attempt, "needs an Option");
    RangeExpressionNode range;
    diagnose(range, "");
    AttributeNode attribute;
    diagnose(attribute, "");
    attribute.target = std::make_unique<LoopControlNode>(false);
    diagnose(attribute, "continue");
    MatchExpressionNode match;
    match.letElse = true;
    diagnose(match, "allowed only inside a block");
    match.cases.emplace_back(nullptr, nullptr);
    diagnose(match, "allowed only inside a block");
    match.letElse = false;
    match.coalesce = true;
    diagnose(match, "needs an Option");
}

void memoryChecks() {
    auto access = std::make_unique<tessmem::Operation>();
    access->region.type = "ui32";
    access->type = basic("Unit");
    access->arguments.push_back(literal("ui64"));
    diagnose(*access, "memory operation outside");
    auto& op = *access;
    BlockNode block;
    block.isUnsafeContext = true;
    block.statements.push_back(std::move(access));
    diagnose(block, "");
    op.arguments.front() = literal("ui32");
    diagnose(block, "");
    op.arguments.front() = std::make_unique<ValueNode>("bad", TokenType::STRING_LITERAL);
    diagnose(block, "memory address must be");
    op.binding = std::make_shared<tessmem::Binding>();
    op.write = true;
    diagnose(block, "memory write requires");
    op.arguments.front() = literal("ui32");
    diagnose(block, "");
    op.pointer = true;
    op.address = 4;
    diagnose(block, "");
}

void methodMatrix() {
    MethodCallNode method;
    method.object = typed(generic("Set", {"Int"}));
    method.methodName = "missing";
    diagnose(method, "has no method");
    method.arguments.push_back(literal("String"));
    for (auto name : {"add", "remove", "discard", "contains", "has"}) {
        method.methodName = name;
        diagnose(method, "set element");
    }
    for (auto name : {"union", "intersection", "difference", "symmetricDifference", "isSubset", "isSuperset", "isDisjoint"}) {
        method.methodName = name;
        method.arguments.front() = literal("Int");
        diagnose(method, "needs a set");
        method.arguments.front() = typed(generic("Set", {"Int"}));
        diagnose(method, "");
    }
    method.arguments.front() = typed(generic("Set", {"String"}));
    diagnose(method, "needs a set");
    method.arguments.front().reset();
    diagnose(method, "needs a set");
    method.object = typed(generic("Dict", {"Int", "Int"}));
    method.arguments.front() = literal("String");
    diagnose(method, "has no method");
    for (auto name : {"contains", "containsKey", "has", "remove", "get"}) {
        method.methodName = name;
        diagnose(method, "dictionary key");
    }
    method.arguments.front() = literal("Int");
    method.arguments.push_back(literal("String"));
    diagnose(method, "default value");
    method.arguments.pop_back();
    method.object = typed(generic("Array", {"Int"}));
    method.methodName = "filter";
    diagnose(method, "predicate must return Boolean");
    for (auto name : {"Boolean", "Bool"}) {
        method.arguments.front() = literal(name);
        diagnose(method, "");
    }
    method.methodName = "map";
    for (auto name : {"Unit", "Void"}) {
        method.arguments.front() = literal(name);
        diagnose(method, "must produce a value");
    }
}

void builtins() {
    FunctionCallNode call;
    call.type = basic("Unit");
    for (auto name : {"ui8", "i16", "ui32", "i64"}) {
        call.functionName = name;
        call.arguments.clear();
        diagnose(call, "requires one integer");
        call.arguments.push_back(literal("String"));
        diagnose(call, "requires one integer");
        call.arguments.front() = literal("Int");
        diagnose(call, "");
    }
    call.functionName = "free";
    diagnose(call, "named owned value");
    call.arguments.front() = std::make_unique<IdentifierNode>("noLocal");
    diagnose(call, "requires an owned value");
    call.functionName = "addAxis";
    diagnose(call, "requires literal axis");
    call.arguments.front() = literal("Int");
    call.arguments.push_back(literal("Int"));
    call.arguments.push_back(literal("Int"));
    diagnose(call, "requires a matrix");
    call.arguments.front() = typed(generic("Tensor", {"Double", "N", "N"}));
    diagnose(call, "requires a matrix");
    call.arguments[1] = typed(generic("Tensor", {"Int", "N"}));
    diagnose(call, "requires a matrix");
    call.arguments[1] = typed(generic("Tensor", {"Double", "N", "N"}));
    diagnose(call, "requires a matrix");
    call.arguments.front() = typed(generic("Tensor", {"Double", "N"}));
    diagnose(call, "requires a matrix");
    call.arguments[2] = std::make_unique<ValueNode>("2", TokenType::INTEGER_LITERAL);
    diagnose(call, "requires literal axis");
    call.arguments[2] = std::make_unique<ValueNode>("0", TokenType::STRING_LITERAL);
    diagnose(call, "requires literal axis");
    for (auto text : {"true", "false", "-42", "+7", "super", "this", "outer.field"}) {
        IdentifierNode id(text);
        diagnose(id, "");
    }
    for (auto text : {"-", "+", "1a", ""}) {
        IdentifierNode id(text);
        diagnose(id, "undefined name");
    }
}

void depthRecovery() {
    auto root = std::make_unique<FunctionCallNode>();
    auto* current = root.get();
    for (int i = 0; i <= 256; ++i) {
        current->functionName = "wrapped";
        current->type = basic("Int");
        if (i != 256) {
            auto inner = std::make_unique<FunctionCallNode>();
            auto* child = inner.get();
            current->arguments.push_back(std::move(inner));
            if (i == 255) {
                auto sibling = std::make_unique<FunctionCallNode>();
                sibling->functionName = "sibling";
                sibling->type = basic("Int");
                current->arguments.push_back(std::move(sibling));
            }
            current = child;
        }
    }
    diagnose(*root, "nests too deeply");
    FunctionCallNode malformed;
    malformed.functionName = "ui8";
    diagnose(malformed, "requires one integer");
}

std::unique_ptr<ClassInstanceCreationNode> tensor(std::initializer_list<int> shape) {
    auto node = std::make_unique<ClassInstanceCreationNode>();
    node->className = "Tensor";
    node->templateArgs.push_back(basic("Double"));
    for (int value : shape) node->templateArgs.push_back(std::make_unique<TypeVariableType>(std::to_string(value)));
    return node;
}

void tensors() {
    auto standalone = tensor({2});
    standalone->stackTensor = true;
    standalone->arguments.emplace_back(literal("Int"));
    standalone->arguments.emplace_back(literal("Int"));
    diagnose(*standalone, "accepts at most one fill");
    standalone->templateArgs.pop_back();
    diagnose(*standalone, "requires compile-time");
    FunctionCallNode axis;
    axis.functionName = "addAxis";
    axis.type = basic("Unit");
    axis.arguments.emplace_back(tensor({2, 3}));
    axis.arguments.emplace_back(tensor({4}));
    axis.arguments.emplace_back(std::make_unique<ValueNode>("0", TokenType::INTEGER_LITERAL));
    diagnose(axis, "bias length mismatch");
    axis.arguments.back() = std::make_unique<ValueNode>("1", TokenType::INTEGER_LITERAL);
    axis.arguments[1] = tensor({3});
    diagnose(axis, "");
    FunctionDeclarationNode fn;
    fn.name = "stackReductions";
    fn.returnType = basic("Unit");
    fn.body = std::make_unique<BlockNode>();
    auto local = std::make_unique<VariableDeclarationNode>();
    local->name = "samples";
    auto value = tensor({3, 3});
    value->stackTensor = true;
    local->initializer = std::move(value);
    fn.body->statements.push_back(std::move(local));
    for (std::string name : {"clone", "sum", "mean", "norm", "zerosLike", "onesLike", "fullLike", "argmin",
                             "argmax", "max", "min", "prod", "transpose", "adjoint", "conjugate", "relu",
                             "softmax", "fillUniform", "fillNormal", "mse", "innerProduct", "outerProduct", "tensorProduct"}) {
        auto call = std::make_unique<FunctionCallNode>();
        call->functionName = name;
        call->type = basic("Unit");
        call->arguments.push_back(std::make_unique<IdentifierNode>("samples"));
        if (name == "innerProduct" || name == "outerProduct" || name == "tensorProduct" || name == "mse")
            call->arguments.push_back(std::make_unique<IdentifierNode>("samples"));
        fn.body->statements.push_back(std::move(call));
    }
    diagnose(fn, "");
}

std::unique_ptr<IdentifierNode> nameNode(const std::string& name) {
    return std::make_unique<IdentifierNode>(name);
}

std::unique_ptr<BlockNode> branch(Expr expr) {
    auto result = std::make_unique<BlockNode>();
    if (expr) result->statements.push_back(std::move(expr));
    return result;
}

void checkPatterns() {
    Scope scope;
    auto tokens = Lexer("enum UnitCheckPair { EmptyPair, PairOfNumbers(left: Int, right: Int) } "
                        "enum UnitCheckFlag { DisabledFlag, EnabledFlag } "
                        "enum UnitCheckRecord { RecordCase(pair: UnitCheckPair, flag: UnitCheckFlag, other: Int) } "
                        "enum UnitCheckBox<T> { EmptyBox, FilledBox(value: T) }").tokenize();
    Parser parser(tokens);
    auto program = parser.parse();
    require(lowerEnums(program.get()), "lower pattern fixtures");
    ClassType pair("UnitCheckPair");
    UnknownType unknown;
    TypeChecker checker;
    auto wildcard = checker.resolvePattern(nullptr, nullptr);
    require(wildcard->kind == PatternNode::Kind::Wildcard, "missing pattern");
    auto variant = checker.resolvePattern(nameNode("UnitCheckPair.PairOfNumbers").get(), &pair);
    require(variant->kind == PatternNode::Kind::Variant && variant->subpatterns.size() == 2 &&
            variant->subpatterns.front()->kind == PatternNode::Kind::Wildcard, "implicit variant fields");
    auto copied = checker.resolvePattern(variant.get(), &pair);
    require(copied->variantName == variant->variantName && copied.get() != variant.get(), "resolved pattern clone");
    auto construct = std::make_unique<EnumConstructNode>();
    construct->enumName = "UnitCheckPair";
    construct->variantName = "PairOfNumbers";
    construct->arguments.push_back(nameNode("first"));
    construct->arguments.push_back(nameNode("second"));
    auto resolved = checker.resolvePattern(construct.get(), &pair);
    require(resolved->subpatterns.size() == 2 && resolved->subpatterns[1]->name == "second", "variant binding");
    checker.resolvePattern(construct.get(), &unknown);
    checker.resolvePattern(construct.get(), nullptr);
    require(!checker.hasErrors(), "unresolved scrutinee");
    auto reject = [&](Expr raw, const std::string& expected) {
        Diagnostics diagnostics;
        TypeChecker rejecting;
        rejecting.resolvePattern(raw.get(), &pair);
        require(rejecting.hasErrors() && diagnostics.text.str().find(expected) != std::string::npos,
                expected + " in " + diagnostics.text.str());
    };
    construct->arguments.pop_back();
    reject(std::move(construct), "sub-pattern");
    reject(nameNode("UnitCheckPair.Missing"), "has no variant");
    reject(nameNode("UnitCheckFlag.DisabledFlag"), "does not match");
    reject(nameNode("DisabledFlag"), "variant of enum");
    reject(literal("Int"), "literal pattern cannot match");
    reject(std::make_unique<BlockNode>(), "unsupported pattern");
    reject(std::make_unique<AccessFieldNode>(literal("Int"), nameNode("x")), "unsupported pattern");
    reject(std::make_unique<AccessFieldNode>(nameNode("x"), literal("Int")), "unsupported pattern");
    auto method = std::make_unique<MethodCallNode>();
    method->object = literal("String");
    method->methodName = "NoSuchVariant";
    reject(std::move(method), "has no variant");
    EnumConstructNode invalid;
    invalid.enumName = "MissingUnitEnum";
    invalid.variantName = "Missing";
    diagnose(invalid, "has no variant");
    invalid.enumName = "UnitCheckPair";
    diagnose(invalid, "has no variant");
    invalid.variantName = "EmptyPair";
    invalid.arguments.push_back(nullptr);
    diagnose(invalid, "takes 0 value");
    invalid.arguments.clear();
    invalid.enumName = "UnitCheckBox";
    invalid.variantName = "EmptyBox";
    invalid.typeArguments.push_back(basic("Double"));
    invalid.typeArguments.push_back(basic("String"));
    diagnose(invalid, "takes 1 type");
    TryNode attempt;
    attempt.expression = typed(pair.clone());
    diagnose(attempt, "needs an Option");
    MatchExpressionNode match;
    match.expression = typed(pair.clone());
    match.cases.emplace_back(nameNode("EmptyPair"), literal("Int"));
    diagnose(match, "PairOfNumbers(_, _)");
    match.cases.emplace_back(nameNode("PairOfNumbers"), literal("Int"));
    diagnose(match, "");
    match.cases[1].second = literal("String");
    diagnose(match, "match case result type mismatch");
    match.lenientArms = true;
    diagnose(match, "");
    require(match.type && match.type->getName() == "Unit", "lenient arm join");
    MatchExpressionNode nested;
    nested.expression = typed(std::make_unique<ClassType>("UnitCheckRecord"));
    auto record = std::make_unique<FunctionCallNode>();
    record->functionName = "RecordCase";
    record->arguments.push_back(nameNode("EmptyPair"));
    record->arguments.push_back(nameNode("DisabledFlag"));
    record->arguments.push_back(std::make_unique<UnitNode>());
    nested.cases.emplace_back(std::move(record), literal("Int"));
    diagnose(nested, "RecordCase(EmptyPair, EnabledFlag, _)");
    nested.cases.emplace_back(nullptr, literal("Int"));
    diagnose(nested, "");
    MatchExpressionNode repeated;
    repeated.expression = typed(pair.clone());
    auto pattern = std::make_unique<FunctionCallNode>();
    pattern->functionName = "PairOfNumbers";
    pattern->arguments.push_back(nameNode("duplicate"));
    pattern->arguments.push_back(nameNode("duplicate"));
    repeated.cases.emplace_back(std::move(pattern), literal("Int"));
    diagnose(repeated, "pattern binds");
    MatchExpressionNode alternatives;
    alternatives.expression = literal("Int");
    alternatives.cases.emplace_back(literal("Int"), literal("Int"));
    alternatives.normalizeCaseData();
    alternatives.alternatives[0].push_back(nameNode("bound"));
    diagnose(alternatives, "cannot bind variables");
    MatchExpressionNode empty;
    diagnose(empty, "");
    require(empty.type && empty.type->getKind() == Type::Kind::UNKNOWN, "missing match arm result");
    empty.cases.emplace_back(nullptr, nullptr);
    diagnose(empty, "");
    empty.guards[0] = literal("Bool");
    diagnose(empty, "");
    empty.guards[0] = nameNode("unboundGuard");
    diagnose(empty, "undefined name");
}

void loopCases() {
    ForStatementNode loop;
    loop.variable = "item";
    diagnose(loop, "");
    loop.iterableExpr = typed(generic("Set", {"Int"}));
    loop.tokenValue = "key";
    diagnose(loop, "iterated with one variable");
    loop.tokenValue.clear();
    loop.iterableExpr = typed(generic("Vector", {"Double"}));
    diagnose(loop, "");
    loop.iterableExpr = typed(std::make_unique<ArrayType>(basic("Int"), 3));
    diagnose(loop, "");
    loop.iterableExpr = typed(generic("Vector", {}));
    diagnose(loop, "cannot iterate");
    loop.iterableExpr = typed(generic("Future", {"Int"}));
    diagnose(loop, "cannot iterate");
    loop.iterableExpr = typed(std::make_unique<UnknownType>());
    diagnose(loop, "value literal");
    IfStatementNode incomplete;
    diagnose(incomplete, "");
    for (bool first : {false, true}) {
        for (bool second : {false, true}) {
            auto conditional = std::make_unique<IfStatementNode>();
            conditional->condition = literal("Boolean");
            conditional->thenBlock = branch(std::make_unique<LoopControlNode>(first));
            conditional->elseBlock = branch(std::make_unique<LoopControlNode>(second));
            auto inner = std::make_unique<IfStatementNode>();
            inner->condition = literal("Boolean");
            inner->thenBlock = branch(std::move(conditional));
            inner->elseBlock = branch(std::make_unique<LoopControlNode>(false));
            loop.iterableExpr = typed(generic("Array", {"Int"}));
            loop.body = branch(std::move(inner));
            diagnose(loop, "");
            WhileStatementNode repeat;
            repeat.condition = literal("Boolean");
            repeat.body = std::move(loop.body);
            diagnose(repeat, "");
        }
    }
    for (int finalAxis : {3, 4}) {
        IfStatementNode condition;
        condition.condition = literal("Boolean");
        condition.thenBlock = branch(tensor({2, 3}));
        condition.elseBlock = branch(tensor({2, finalAxis}));
        diagnose(condition, "");
    }
}

std::unique_ptr<FunctionType> unarySignature(T parameter) {
    auto signature = std::make_unique<FunctionType>();
    signature->parameterTypes.push_back(std::move(parameter));
    signature->returnType = basic("Int");
    return signature;
}

void higherOrderCalls() {
    auto invoke = [](T parameter, Expr argument, const std::string& expected) {
        CallExpressionNode call;
        call.callee = typed(unarySignature(std::move(parameter)));
        call.arguments.push_back(std::move(argument));
        diagnose(call, expected);
    };
    for (auto type : {"Int", "Float", "Double", "Real", "Long", "Boolean", "Bool", "Char", "ui8"}) {
        invoke(unarySignature(basic(type)), typed(unarySignature(basic(type))), "");
        invoke(unarySignature(basic(type)), typed(unarySignature(basic("String"))), "incompatible function signature");
        invoke(basic(type), literal("String"), "has type");
        invoke(basic("String"), literal(type), "has type");
    }
    for (bool mutableBorrow : {false, true}) {
        auto borrowed = std::make_unique<BorrowType>(basic("Int"), mutableBorrow);
        invoke(borrowed->clone(), literal("Int"), mutableBorrow ? "requires '&mut'" : "requires '&'");
        Scope scope;
        VariableDeclarationNode local("target", basic("Int"), literal("Int"), true);
        TypeChecker checker;
        checker.visit(local);
        auto ref = [&](bool mut) { return std::make_unique<PrefixExpressionNode>(mut ? "&mut" : "&", nameNode("target")); };
        invoke(borrowed->clone(), ref(mutableBorrow), "");
        invoke(borrowed->clone(), ref(!mutableBorrow), mutableBorrow ? "requires '&mut'" : "requires '&'");
        invoke(generic("Array", {"Int"}), ref(mutableBorrow), "takes ownership");
    }
    for (auto name : {"Array", "Vector"}) {
        auto access = std::make_unique<ArrayAccessNode>();
        access->array = typed(generic("Array", {"Int"}));
        access->index = literal("Int");
        invoke(generic(name, {"Int"}), std::move(access), "takes ownership of an array");
    }
}

void closures() {
    LambdaExpressionNode lambda;
    lambda.captureVariables = {"", "&", "=", "unknownCapture"};
    diagnose(lambda, "unknown lambda capture");
    lambda.captureVariables.clear();
    lambda.arguments.emplace_back(nullptr);
    lambda.arguments.push_back(literal("Int"));
    auto parameter = std::make_unique<ParameterNode>();
    parameter->name = "borrowed";
    parameter->type = std::make_unique<BorrowType>(basic("Int"), true);
    lambda.arguments.push_back(std::move(parameter));
    diagnose(lambda, "");
    auto symbolic = std::make_unique<ParameterNode>();
    symbolic->name = "matrix";
    std::vector<T> genericArgs;
    genericArgs.push_back(basic("Double"));
    genericArgs.push_back(std::make_unique<TensorAxisType>(TensorAxisType::Form::Symbol, ":_n"));
    symbolic->type = std::make_unique<GenericType>(basic("Tensor"), genericArgs);
    lambda.arguments.push_back(std::move(symbolic));
    diagnose(lambda, "cannot bind named tensor dimensions");
    for (bool mutableLocal : {false, true}) {
        BlockNode scope;
        scope.statements.push_back(std::make_unique<VariableDeclarationNode>("local", basic("Int"),
                                                                            literal("Int"), mutableLocal));
        auto capture = std::make_unique<LambdaExpressionNode>();
        capture->capturesByReference = true;
        capture->captureVariables = {"local"};
        capture->body = nameNode("local");
        scope.statements.push_back(std::move(capture));
        diagnose(scope, "");
    }
    BlockNode escaped;
    escaped.statements.push_back(std::make_unique<VariableDeclarationNode>("data", generic("Array", {"Int"}),
                                                                          typed(generic("Array", {"Int"}))));
    auto closure = std::make_unique<LambdaExpressionNode>();
    closure->escapes = true;
    closure->body = nameNode("data");
    escaped.statements.push_back(std::move(closure));
    escaped.statements.push_back(nameNode("data"));
    diagnose(escaped, "use of moved value");
}

void partialNodes() {
    TypeChecker checker;
    BasicType width("ui8");
    checker.visitExpecting(nullptr, &width);
    IfStatementNode branch;
    branch.thenBlock = std::make_unique<BlockNode>();
    checker.contextualizeInteger(&branch, &width);
    UnaryExpressionNode logical("!", literal("Int"));
    checker.contextualizeInteger(&logical, &width);
    BinaryExpressionNode comparison(literal("Int"), "==", literal("Int"));
    checker.contextualizeInteger(&comparison, &width);
    require(!checker.hasErrors() && logical.expression->getType()->getName() == "Int" &&
            comparison.left->getType()->getName() == "Int", "non-integer operators preserve operands");
    ArrayCreationNode create;
    create.elements.push_back(nullptr);
    create.elements.push_back(literal("Int"));
    diagnose(create, "array creation");
    TupleExpressionNode tuple;
    tuple.elements.push_back(nullptr);
    tuple.elements.push_back(nameNode("false"));
    diagnose(tuple, "");
    ArrayAccessNode access;
    diagnose(access, "array access");
    AccessFieldNode field;
    diagnose(field, "field access");
    MethodCallNode method;
    diagnose(method, "Failed to resolve type for method call");
    method.type = basic("Unit");
    diagnose(method, "");
    method.object = nameNode("super");
    diagnose(method, "");
    MapStatementNode map;
    map.variable = "element";
    diagnose(map, "");
    PrefixExpressionNode await("await", nullptr);
    diagnose(await, "only valid inside");
    PrefixExpressionNode wrongFuture("await", typed(generic("Array", {"Int"})));
    diagnose(wrongFuture, "only valid inside");
    PostfixExpressionNode postfix;
    diagnose(postfix, "postfix expression");
    UnaryExpressionNode unary;
    unary.op = "*";
    diagnose(unary, "requires unsafe pointer");
    TemplateDeclarationNode templ;
    templ.typeParameters.push_back("T");
    diagnose(templ, "");
    ArrayLiteralNode literalArray;
    ArrayType array(basic("Int"), 0);
    diagnose(literalArray, "", &array);
    literalArray.elements.push_back(nullptr);
    diagnose(literalArray, "", generic("Array", {}).get());
    diagnose(literalArray, "", generic("Set", {"Int"}).get());
    ArrayLiteralNode unknownArray;
    diagnose(unknownArray, "array literal", std::make_unique<GenericType>().get());
    WhileStatementNode loop;
    loop.contracts = std::make_shared<ContractClauses>();
    loop.contracts->invariants.push_back({typed(std::make_unique<UnknownType>())});
    diagnose(loop, "value literal");
    AssignmentExpressionNode assignment;
    diagnose(assignment, "Failed to resolve type for assignment expression");
    assignment.right = std::make_unique<DictLiteralNode>();
    diagnose(assignment, "assignment expression");
    assignment.right = typed(std::make_unique<BorrowType>(basic("Int"), false));
    diagnose(assignment, "assignment expression");
    assignment.right.reset();
    assignment.left = literal("Int");
    diagnose(assignment, "");
    for (auto name : {"free", "innerProduct", "Shared"}) {
        FunctionCallNode call;
        call.functionName = name;
        call.type = basic("Unit");
        diagnose(call, "");
    }
    FunctionCallNode macro;
    macro.functionName = "$typed_missingCheckerMacro";
    diagnose(macro, "TM_TYPE: invalid signature");
    require(macros::registerTypedModule("typed macro checkerPass(arg) { yield arg; }"), "register checkerPass");
    macro.functionName = "$typed_checkerPass";
    diagnose(macro, "invalid signature");
    macro.arguments.push_back(std::make_unique<RangeExpressionNode>());
    diagnose(macro, "unresolved input");
    FunctionCallNode explicitSum;
    explicitSum.functionName = "sum";
    explicitSum.type = basic("Int");
    explicitSum.explicitTypeArgs.push_back(basic("Int"));
    explicitSum.arguments.push_back(nullptr);
    diagnose(explicitSum, "");
}

void inheritedFields() {
    Scope scope;
    auto field = []() { return std::make_unique<AccessFieldNode>(nameNode("super"), nameNode("slot")); };
    diagnose(*field(), "no inherited field");
    auto parent = std::make_unique<ClassSymbol>("SuperFixture", nullptr, "");
    auto child = std::make_unique<ClassSymbol>("SubFixture", nullptr, "SuperFixture");
    auto* base = parent.get();
    auto* derived = child.get();
    require(scope.symbols.addSymbol("SuperFixture", std::move(parent)), "parent symbol");
    require(scope.symbols.addSymbol("SubFixture", std::move(child)), "child symbol");
    auto receiver = std::make_unique<Symbol>("this", std::make_unique<ClassType>("SubFixture"), nullptr,
                                              false, SymbolType::VARIABLE);
    require(scope.symbols.addSymbol("this", std::move(receiver)), "receiver");
    base->superClassName = "SubFixture";
    diagnose(*field(), "no inherited field");
    base->superClassName.clear();
    auto slot = [](T type, bool mut) {
        return std::make_unique<Symbol>("slot", std::move(type), nullptr, mut, SymbolType::FIELD);
    };
    base->constructorParams["slot"] = slot(nullptr, false);
    diagnose(*field(), "no inherited field");
    base->constructorParams["slot"] = slot(basic("Int"), false);
    base->constructorParamOrder = {"slot"};
    derived->constructorParams["slot"] = nullptr;
    diagnose(*field(), "incompatible inherited field");
    derived->constructorParams["slot"] = slot(basic("Double"), false);
    diagnose(*field(), "incompatible inherited field");
    derived->constructorParams["slot"] = slot(nullptr, false);
    diagnose(*field(), "incompatible inherited field");
    derived->constructorParams["slot"] = slot(basic("Int"), true);
    diagnose(*field(), "incompatible inherited field");
    derived->constructorParams["slot"] = slot(basic("Int"), false);
    derived->constructorParamOrder = {"other"};
    diagnose(*field(), "incompatible inherited field");
    derived->constructorParamOrder = {"slot"};
    auto good = field();
    diagnose(*good, "");
    require(good->getType()->getName() == "Int", "inherited field type");
}

void pipelineCases() {
    for (std::string name : {"Dict", "Set", "Shared", "Weak", "List", "Array"}) {
        for (bool valid : {true, false}) {
            PipelineCallNode stage;
            bool collection = name == "Dict" || name == "Set";
            stage.functionName = valid ? (collection ? "size" : "get") : "unknownMethod";
            stage.type = basic("Int");
            stage.arguments.push_back(typed(name == "Dict" ? generic(name, {"Int", "Int"}) : generic(name, {"Int"})));
            diagnose(stage, "");
            require(bool(stage.method) == (valid && (collection || name == "Shared" || name == "Weak")), name + " pipeline resolution");
            if (stage.method) diagnose(stage, "");
        }
    }
    PipelineCallNode unresolved;
    unresolved.functionName = "size";
    unresolved.type = basic("Int");
    unresolved.arguments.push_back(typed(std::make_unique<UnknownType>()));
    diagnose(unresolved, "value literal");
    FunctionCallNode shared;
    shared.functionName = "Shared";
    shared.type = generic("Shared", {"Int"});
    shared.arguments.push_back(literal("Int"));
    diagnose(shared, "");
    auto local = nameNode("constPattern");
    Scope scope;
    scope.symbols.addSymbol("constPattern", std::make_unique<Symbol>("constPattern", basic("Int"), nullptr,
                                                                    false, SymbolType::VARIABLE));
    TypeChecker checker;
    auto result = checker.resolvePattern(local.get(), basic("Int").get());
    require(!checker.hasErrors() && result->kind == PatternNode::Kind::Literal, "existing name compares by value");
}

void writes() {
    auto borrowed = [] { return typed(std::make_unique<BorrowType>(basic("Int"), false)); };
    AssignmentExpressionNode borrow(borrowed(), borrowed(), "<-");
    diagnose(borrow, "cannot store a borrowed reference");
    borrow.op = "+=";
    diagnose(borrow, "");
    AssignmentExpressionNode assign(typed(generic("Set", {"Int"})), std::make_unique<DictLiteralNode>());
    diagnose(assign, "");
    diagnose(assign, "");
    auto dict = std::make_unique<ArrayAccessNode>();
    dict->array = typed(generic("Dict", {"Int", "Int"}));
    dict->index = literal("Int");
    AssignmentExpressionNode key(std::move(dict), literal("String"), "<-");
    diagnose(key, "assigned value");
    BlockNode ghost;
    ghost.isSpecification = true;
    ghost.statements.push_back(std::make_unique<AssignmentExpressionNode>(literal("Int"), literal("Int")));
    diagnose(ghost, "this target");
    ghost.statements.clear();
    ghost.statements.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("outside"), literal("Int")));
    diagnose(ghost, "ghost variables");
    for (bool mut : {true, false}) {
        Scope scope;
        auto type = std::make_unique<BorrowType>(basic("Int"), mut);
        scope.symbols.addSymbol("alias", std::make_unique<Symbol>("alias", std::move(type), nullptr, false, SymbolType::VARIABLE));
        PrefixExpressionNode moved("<-", nameNode("alias"));
        diagnose(moved, "cannot move out of the borrow");
        AssignmentExpressionNode indirect(nameNode("alias"), borrowed());
        diagnose(indirect, "cannot store a borrowed reference");
    }
    for (auto op : {"async", "go"}) {
        auto call = std::make_unique<FunctionCallNode>();
        call->functionName = "notAFunction";
        call->type = basic("Int");
        PrefixExpressionNode invalid(op, std::move(call));
        diagnose(invalid, "requires a call of a named function");
    }
    for (auto op : {"=", "<-", "+="}) {
        auto target = std::make_unique<ArrayAccessNode>();
        target->array = typed(generic("Dict", {"Int", "Int"}));
        target->index = literal("Int");
        AssignmentExpressionNode update(std::move(target), literal("Int"), op);
        diagnose(update, "");
    }
}

void invalidViews() {
    for (std::string mode : {"bare", "mut", "temporary", "oversized", "mutableLocal", "index", "whole"}) {
        FunctionDeclarationNode fn;
        fn.name = "view" + mode;
        fn.returnType = basic("Unit");
        fn.body = std::make_unique<BlockNode>();
        auto& body = fn.body->statements;
        body.push_back(std::make_unique<VariableDeclarationNode>("matrix", nullptr, tensor({3, 4}), mode == "mutableLocal"));
        auto slice = std::make_unique<ArrayAccessNode>();
        if (mode == "temporary") slice->array = tensor({3, 4});
        else slice->array = nameNode("matrix");
        for (int i = 0; i < (mode == "oversized" ? 3 : 2); ++i) {
            auto part = std::make_unique<ArrayIndexSpec>();
            part->isSlice = true;
            slice->indices.push_back(std::move(part));
        }
        auto view = std::make_unique<PrefixExpressionNode>(mode == "mut" ? "&mut" : "&", std::move(slice));
        if (mode == "bare") body.push_back(std::move(view));
        else body.push_back(std::make_unique<VariableDeclarationNode>("view", nullptr, std::move(view)));
        if (mode == "index") {
            auto access = std::make_unique<ArrayAccessNode>();
            access->array = nameNode("view");
            access->index = literal("Int");
            body.push_back(std::move(access));
            diagnose(fn, "one scalar index");
        } else if (mode == "whole") {
            body.push_back(nameNode("view"));
            diagnose(fn, "local read-only indexing");
        } else diagnose(fn, "read-only tensor view");
    }
}

void macroLimits() {
    std::string source = "typed macro checkerMissingYield(arg): Int { require type(arg) == Int; } typed macro checkerLong(): Int { yield 1";
    for (int i = 0; i < 520; ++i) source += " + 1";
    source += "; }";
    require(macros::registerTypedModule(source), "register macro limits");
    FunctionCallNode call;
    call.functionName = "$typed_checkerMissingYield";
    call.arguments.push_back(literal("Int"));
    diagnose(call, "missing yield");
    call.arguments.clear();
    call.functionName = "$typed_checkerLong";
    diagnose(call, "expression token limit");
    call.functionName = "$typed_checkerPass";
    auto inner = std::make_unique<FunctionCallNode>();
    inner->functionName = "runtimeOnly";
    inner->type = basic("Int");
    call.arguments.push_back(std::make_unique<BinaryExpressionNode>(std::move(inner), "+", literal("Int")));
    diagnose(call, "");
    FunctionCallNode constant;
    constant.functionName = "$constexpr";
    constant.arguments.push_back(nameNode("missingConstant"));
    diagnose(constant, "undefined name");
}

void namedCalls() {
    Scope scope;
    for (auto name : {"spawn", "threadStart"}) {
        const bool inserted = declaredIntrinsics().insert(name).second;
        FunctionCallNode task;
        task.functionName = name;
        task.type = basic("Int");
        diagnose(task, "takes exactly one argument");
        auto lambda = std::make_unique<LambdaExpressionNode>();
        lambda->capturesByReference = true;
        task.arguments.push_back(std::move(lambda));
        diagnose(task, "may not capture by reference");
        task.arguments.front() = nameNode("unknownWorker");
        diagnose(task, "expects a lambda literal");
        task.arguments.front() = literal("Int");
        diagnose(task, "expects a lambda literal");
        if (inserted) declaredIntrinsics().erase(name);
    }
    auto declare = [&](const std::string& name, T input) {
        auto fn = std::make_unique<FunctionSymbol>(name, unarySignature(std::move(input)), nullptr, false, SymbolType::FUNCTION);
        require(scope.symbols.addSymbol(name, std::move(fn)), "bind " + name);
    };
    declare("checkerChar", basic("Char"));
    declare("checkerNat", basic("Nat"));
    declare("checkerReference", std::make_unique<BorrowType>(basic("Int"), false));
    for (auto name : {"checkerChar", "checkerNat", "checkerReference"}) {
        FunctionCallNode call;
        call.functionName = name;
        call.type = basic("Int");
        call.arguments.push_back(literal("String"));
        diagnose(call, "no matching overload");
    }
    declare("addAxis", basic("Int"));
    declare("Shared", basic("Int"));
    for (auto name : {"addAxis", "Shared"}) {
        FunctionCallNode user;
        user.functionName = name;
        user.type = basic("Int");
        user.arguments.push_back(literal("Int"));
        frame::Bindings bindings;
        bindings[&user] = nullptr;
        TypeChecker checker;
        checker.frameTargets = &bindings;
        checker.visit(user);
        require(!checker.hasErrors() && !bindings.count(&user), "clear stale frame target");
    }
    FunctionCallNode conversion;
    conversion.functionName = "Long";
    conversion.arguments.push_back(literal("ui32"));
    diagnose(conversion, "");
    FunctionCallNode shared;
    shared.functionName = "free";
    shared.type = basic("Unit");
    shared.arguments.push_back(nameNode("checkerNat"));
    diagnose(shared, "requires an owned value");
}

void assignments() {
    AssignmentExpressionNode update(typed(generic("Dict", {"Int", "Int"})), std::make_unique<DictLiteralNode>());
    diagnose(update, "");
    auto nestedType = generic("Dict", {"Int", "Int"});
    auto* dict = static_cast<GenericType*>(nestedType.get());
    dict->typeArguments[1] = generic("Dict", {"Int", "Int"});
    DictLiteralNode malformed;
    malformed.type = std::move(nestedType);
    malformed.keys.push_back(literal("Int"));
    malformed.values.push_back(literal("Int"));
    diagnose(malformed, "dictionary value");
    DictLiteralNode stale;
    stale.type = basic("Int");
    stale.keys.push_back(literal("Int"));
    stale.values.push_back(literal("Int"));
    diagnose(stale, "");
    AssignmentExpressionNode noContainer(std::make_unique<ArrayAccessNode>(), literal("Int"));
    diagnose(noContainer, "array access");
    AccessFieldNode access(nameNode("this"), nullptr);
    diagnose(access, "field access");
    AssignmentExpressionNode badField(std::make_unique<AccessFieldNode>(), literal("Int"));
    diagnose(badField, "field access");
    PrefixExpressionNode absent("<-", nameNode("unknownOwner"));
    diagnose(absent, "undefined name");
    Scope scope;
    auto variable = [&](std::string name, T type) {
        scope.symbols.addSymbol(name, std::make_unique<Symbol>(name, std::move(type), nullptr, true, SymbolType::VARIABLE));
    };
    variable("mutableTarget", basic("Int"));
    variable("ownedBuffer", generic("Array", {"Int"}));
    variable("slot", generic("Array", {"Int"}));
    variable("callable", basic("Int"));
    AssignmentExpressionNode transfer(nameNode("slot"), nameNode("ownedBuffer"));
    diagnose(transfer, "ownership transfer requires");
    transfer.op = "<-";
    diagnose(transfer, "");
    AssignmentExpressionNode add(nameNode("mutableTarget"), literal("Int"), "+=");
    diagnose(add, "");
    auto deferred = std::make_unique<FunctionCallNode>();
    deferred->functionName = "callable";
    deferred->type = basic("Unit");
    PrefixExpressionNode async("go", std::move(deferred));
    diagnose(async, "requires a call of a named function");
    for (auto op : {"&", "<-"}) {
        auto indexed = std::make_unique<ArrayAccessNode>();
        indexed->array = nameNode("ownedBuffer");
        indexed->index = literal("Int");
        PrefixExpressionNode item(op, std::move(indexed));
        diagnose(item, "");
    }
    TupleExpressionNode tuple;
    tuple.elements.push_back(nameNode("mutableTarget"));
    tuple.elements.push_back(nameNode("ownedBuffer"));
    diagnose(tuple, "");
    LambdaExpressionNode capture;
    variable("noType", nullptr);
    capture.captureVariables.push_back("noType");
    diagnose(capture, "unknown lambda capture");
}


void deferredAndStack() {
    for (std::string op : {"=", "<-"}) {
        FunctionDeclarationNode function;
        function.name = "deferredFixture";
        function.returnType = basic("Unit");
        function.body = std::make_unique<BlockNode>();
        auto& body = function.body->statements;
        auto deferred = std::make_unique<VariableDeclarationNode>("pending", unarySignature(basic("Int")), nullptr);
        deferred->hasExplicitType = true;
        body.push_back(std::move(deferred));
        auto capture = std::make_unique<LambdaExpressionNode>();
        capture->captureVariables = {"pending"};
        body.push_back(std::move(capture));
        auto call = std::make_unique<FunctionCallNode>();
        call->functionName = "pending";
        call->type = basic("Int");
        body.push_back(std::move(call));
        body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("pending"), std::make_unique<LambdaExpressionNode>(), op));
        auto block = branch(std::make_unique<FunctionDeclarationNode>(function));
        diagnose(*block, "uninitialized val");
        diagnose(*block, "lambda parameter count mismatch");
    }
    for (bool mut : {false, true}) {
        FunctionDeclarationNode function;
        function.name = "localRebind";
        function.returnType = basic("Unit");
        function.body = std::make_unique<BlockNode>();
        auto value = tensor({2, 2});
        value->stackTensor = true;
        auto& body = function.body->statements;
        body.push_back(std::make_unique<VariableDeclarationNode>("localMatrix", nullptr, std::move(value), mut));
        auto fresh = tensor({2, 2});
        fresh->stackTensor = true;
        body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("localMatrix"), std::move(fresh)));
        diagnose(function, mut ? "" : "unborrowed var");
    }
}

void incompleteTypes() {
    struct Unresolved : ExpressionNode {
        T getType() override { return nullptr; }
    };
    struct UnresolvedConstructor : ClassInstanceCreationNode {
        T getType() override { return nullptr; }
    };
    IntRangeNode range;
    range.sizes.emplace_back(std::make_unique<Unresolved>());
    diagnose(range, "Range bounds must be Int");
    UnaryExpressionNode pointer("*", std::make_unique<Unresolved>());
    diagnose(pointer, "raw pointer dereference");
    AssignmentExpressionNode assignment(literal("Int"), std::make_unique<Unresolved>());
    diagnose(assignment, "resolve type for expression");
    UnresolvedConstructor ctor;
    ctor.className = "Incomplete";
    ctor.arguments.push_back(nullptr);
    diagnose(ctor, "class instance creation");
    AssignmentExpressionNode narrowing(literal("String"), literal("ui8"));
    diagnose(narrowing, "incompatible integer assignment");
    DictLiteralNode dict;
    dict.type = generic("Dict", {"Int", "Int"});
    dict.keys.push_back(literal("Double"));
    dict.values.push_back(literal("Double"));
    diagnose(dict, "dictionary key");
    diagnose(dict, "dictionary value");
    auto receiver = std::make_unique<Symbol>("this", nullptr, nullptr, false, SymbolType::VARIABLE);
    Scope scope;
    require(scope.symbols.addSymbol("this", std::move(receiver)), "receiver without type");
    AccessFieldNode access(nameNode("super"), nameNode("x"));
    diagnose(access, "no inherited field");
    auto direct = ClassType("DirectFixture");
    scope.symbols.lookup("this")->type = direct.clone();
    auto cls = std::make_unique<ClassSymbol>("DirectFixture", nullptr, "");
    cls->fields["x"] = std::make_unique<Symbol>("x", nullptr, nullptr, true, SymbolType::FIELD);
    require(scope.symbols.addSymbol("DirectFixture", std::move(cls)), "direct fixture");
    diagnose(access, "no inherited field");
    AccessFieldNode member(nameNode("this"), nameNode("x"));
    diagnose(member, "");
}

void templateAndFrameChecks() {
    Scope scope;
    auto declaration = std::make_unique<TemplateSymbol>();
    auto* tmpl = declaration.get();
    tmpl->name = "templateFixture";
    tmpl->templateParams.emplace_back("T");
    require(scope.symbols.addSymbol(tmpl->name, std::move(declaration)), "template symbol");
    FunctionCallNode call;
    call.functionName = "templateFixture";
    call.type = basic("Int");
    call.explicitTypeArgs.push_back(nullptr);
    call.explicitTypeArgs.push_back(basic("Int"));
    diagnose(call, "");
    auto fn = std::make_unique<FunctionDeclarationNode>();
    fn->parameters.push_back(nullptr);
    auto incomplete = std::make_unique<ParameterNode>();
    incomplete->type.reset();
    fn->parameters.push_back(std::move(incomplete));
    auto concrete = std::make_unique<ParameterNode>();
    concrete->type = basic("Double");
    fn->parameters.push_back(std::move(concrete));
    auto abstract = std::make_unique<ParameterNode>();
    abstract->type = std::make_unique<TypeVariableType>("T");
    fn->parameters.push_back(std::move(abstract));
    tmpl->declaration = std::move(fn);
    call.explicitTypeArgs.clear();
    diagnose(call, "");
    for (int i = 0; i < 4; ++i) call.arguments.emplace_back(nullptr);
    diagnose(call, "");
    call.arguments.back() = literal("Double");
    diagnose(call, "");
    auto task = std::make_unique<FunctionSymbol>("badWorker", basic("Int"), nullptr, false, SymbolType::FUNCTION);
    require(scope.symbols.addSymbol("badWorker", std::move(task)), "incomplete callable");
    FunctionCallNode launch;
    launch.functionName = "spawn";
    launch.type = basic("Int");
    launch.arguments.push_back(nameNode("badWorker"));
    bool fresh = declaredIntrinsics().insert("spawn").second;
    diagnose(launch, "expects a lambda literal");
    if (fresh) declaredIntrinsics().erase("spawn");
    FunctionCallNode bad;
    bad.functionName = "badWorker";
    diagnose(bad, "no matching overload");
}

void tensorChanges() {
    for (std::string mode : {"constant", "variable", "other", "borrow", "slice", "float", "legacy", "alias"}) {
        FunctionDeclarationNode fn;
        fn.name = "changes" + mode;
        fn.returnType = basic("Unit");
        fn.body = std::make_unique<BlockNode>();
        auto& body = fn.body->statements;
        auto init = tensor({3, 2});
        init->stackTensor = true;
        if (mode == "float") init->templateArgs[0] = basic("Float");
        body.push_back(std::make_unique<VariableDeclarationNode>("buffer", nullptr, std::move(init), mode == "borrow"));
        auto next = tensor({3, 2});
        if (mode == "constant") {
            body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("buffer"), literal("Int")));
            diagnose(fn, "cannot reassign immutable");
        } else if (mode == "variable" || mode == "other" || mode == "borrow") {
            if (mode == "borrow") body.push_back(std::make_unique<PrefixExpressionNode>("&", nameNode("buffer")));
            next->stackTensor = mode != "variable";
            body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("buffer"), std::move(next),
                                                                       mode == "other" ? "<-" : "="));
            diagnose(fn, mode == "borrow" ? "unborrowed var" : "cannot reassign immutable");
        } else {
            auto access = std::make_unique<ArrayAccessNode>();
            access->array = nameNode("buffer");
            access->indices.emplace_back(std::make_unique<ArrayIndexSpec>());
            access->indices.front()->isSlice = true;
            access->indices.emplace_back(std::make_unique<ArrayIndexSpec>());
            access->indices.back()->index = literal("Int");
            auto ref = std::make_unique<PrefixExpressionNode>(mode == "slice" ? "+" : "&", std::move(access));
            if (mode == "alias") body.push_back(std::make_unique<PrefixExpressionNode>("&", nameNode("buffer")));
            body.push_back(std::make_unique<VariableDeclarationNode>("window", nullptr, std::move(ref)));
            if (mode == "float") {
                auto sum = std::make_unique<FunctionCallNode>();
                sum->functionName = "sum";
                sum->type = basic("Float");
                sum->arguments.push_back(nameNode("window"));
                body.push_back(std::move(sum));
            }
            const auto previous = isStrictOwnership();
            setStrictOwnership(mode != "legacy");
            diagnose(fn, mode == "legacy" ? "strict mode" : mode == "alias" ? "outstanding alias" :
                         mode == "float" ? "local read-only indexing" : "");
            setStrictOwnership(previous);
        }
    }
}

void trackedFrames() {
    for (bool spec : {false, true}) {
        Scope scope;
        Diagnostics output;
        ProgramNode module;
        auto declaration = std::make_unique<FunctionDeclarationNode>();
        declaration->name = spec ? "onlySpecification" : "frameCandidate";
        declaration->body = std::make_unique<BlockNode>();
        declaration->returnType = basic("Unit");
        declaration->isSpecification = spec;
        auto call = std::make_unique<FunctionCallNode>();
        call->functionName = declaration->name;
        call->type = basic("Unit");
        auto* target = declaration.get();
        auto* invocation = call.get();
        module.statements.push_back(std::move(declaration));
        module.statements.push_back(std::move(call));
        frame::Bindings bindings;
        TypeChecker checker;
        checker.frameTargets = &bindings;
        checker.visit(module);
        if (spec) require(output.text.str().find("only specifications can call") != std::string::npos, "specification call " + output.text.str());
        else require(!checker.hasErrors() && bindings.count(invocation) && bindings.at(invocation) == target, "function binding " + output.text.str());
    }
}

void moveEntries() {
    auto read = [] {
        auto call = std::make_unique<MethodCallNode>();
        call->methodName = "get";
        auto value = generic("Dict", {"Int", "Int"});
        static_cast<GenericType*>(value.get())->typeArguments[1] = generic("Array", {"Int"});
        call->object = typed(std::move(value));
        call->arguments.push_back(literal("Int"));
        call->type = generic("Array", {"Int"});
        return call;
    };
    auto old = isStrictOwnership();
    setStrictOwnership(true);
    PrefixExpressionNode move("<-", read());
    diagnose(move, "cannot move out");
    AssignmentExpressionNode assignment(typed(generic("Array", {"Int"})), read());
    diagnose(assignment, "cannot take ownership of a dictionary entry");
    Scope scope;
    require(scope.symbols.addSymbol("borrowSlot", std::make_unique<Symbol>("borrowSlot",
        std::make_unique<BorrowType>(basic("Int"), true), nullptr, true, SymbolType::VARIABLE)), "borrow slot");
    PrefixExpressionNode transfer("<-", nameNode("borrowSlot"));
    diagnose(transfer, "cannot move out of the borrow");
    setStrictOwnership(old);
}

void deferredWrites() {
    for (std::string mode : {"store", "compound", "value"}) {
        auto function = std::make_unique<FunctionDeclarationNode>();
        function->name = "pendingWrite" + mode;
        function->returnType = basic("Unit");
        function->body = std::make_unique<BlockNode>();
        auto& body = function->body->statements;
        auto type = mode == "value" ? unarySignature(basic("Int")) : basic("Int");
        auto deferred = std::make_unique<VariableDeclarationNode>("pending", std::move(type), nullptr);
        deferred->hasExplicitType = true;
        body.push_back(std::move(deferred));
        auto value = mode == "value" ? typed(unarySignature(basic("Int"))) : literal("Int");
        body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("pending"), std::move(value),
                                                                   mode == "compound" ? "+=" : "="));
        auto block = branch(std::move(function));
        diagnose(*block, mode == "compound" ? "uninitialized val" : "");
    }
}

void axisProofs() {
    for (std::string mode : {"borrowMatrix", "borrowBias", "matrix", "bias"}) {
        auto matrix = tensor({2, 3});
        auto bias = tensor({2});
        FunctionCallNode axis;
        axis.functionName = "addAxis";
        axis.type = basic("Unit");
        if (mode == "matrix") axis.arguments.emplace_back(typed(matrix->getType()));
        else if (mode == "borrowMatrix") axis.arguments.emplace_back(typed(std::make_unique<BorrowType>(matrix->getType(), false)));
        else axis.arguments.emplace_back(std::move(matrix));
        if (mode == "bias") axis.arguments.emplace_back(typed(bias->getType()));
        else if (mode == "borrowBias") axis.arguments.emplace_back(typed(std::make_unique<BorrowType>(bias->getType(), false)));
        else axis.arguments.emplace_back(std::move(bias));
        axis.arguments.push_back(std::make_unique<ValueNode>("0", TokenType::INTEGER_LITERAL));
        diagnose(axis, mode == "matrix" || mode == "bias" ? "" : "requires a matrix and vector");
    }
    ClassInstanceCreationNode creation;
    creation.className = "UnlistedClass";
    auto named = std::make_unique<AssignmentExpressionNode>(nameNode("argument"), literal("Int"));
    named->isNamedArgument = true;
    creation.arguments.push_back(std::move(named));
    diagnose(creation, "named arguments need a function");
}

void incompleteCalls() {
    Scope scope;
    auto bind = [&](const std::string& name, T type, SymbolType kind = SymbolType::VARIABLE) {
        auto entry = std::make_unique<Symbol>(name, std::move(type), nullptr, true, kind);
        require(scope.symbols.addSymbol(name, std::move(entry)), "bind " + name);
    };
    auto sig = unarySignature(basic("Int"));
    static_cast<FunctionType*>(sig.get())->parameterTypes[0].reset();
    bind("partialCallable", std::move(sig));
    FunctionCallNode call;
    call.type = basic("Int");
    call.functionName = "partialCallable";
    diagnose(call, "");
    call.functionName = "Shared";
    call.arguments.emplace_back(nullptr);
    diagnose(call, "");
    bind("ownedField", generic("Array", {"Int"}), SymbolType::FIELD);
    bind("dest", generic("Array", {"Int"}));
    AssignmentExpressionNode transfer(nameNode("dest"), nameNode("ownedField"));
    diagnose(transfer, "field");
    bind("withoutType", nullptr);
    PrefixExpressionNode move("<-", nameNode("withoutType"));
    diagnose(move, "");
    const auto old = isStrictOwnership();
    setStrictOwnership(false);
    PrefixExpressionNode legacy("<-", nameNode("dest"));
    diagnose(legacy, "");
    setStrictOwnership(old);
    ArrayLiteralNode empty;
    empty.type = generic("Array", {"Int"});
    diagnose(empty, "");
    auto decl = std::make_unique<TemplateSymbol>();
    decl->name = "asyncTemplate";
    require(scope.symbols.addSymbol("asyncTemplate", std::move(decl)), "template task");
    auto invocation = std::make_unique<FunctionCallNode>();
    invocation->functionName = "asyncTemplate";
    invocation->type = basic("Unit");
    PrefixExpressionNode task("go", std::move(invocation));
    diagnose(task, "");
}

void additionalWrites() {
    for (std::string mode : {"lambda", "nested", "borrow", "unsafe", "tuple", "moved"}) {
        auto function = std::make_unique<FunctionDeclarationNode>();
        function->name = "localWrite" + mode;
        function->returnType = basic("Unit");
        function->isUnsafe = mode == "unsafe";
        function->body = std::make_unique<BlockNode>();
        auto& body = function->body->statements;
        body.push_back(std::make_unique<VariableDeclarationNode>("n", basic("Int"), literal("Int"), true));
        if (mode == "lambda" || mode == "nested") {
            auto deferred = std::make_unique<VariableDeclarationNode>("pending", mode == "lambda" ? unarySignature(basic("Int")) : basic("Int"), nullptr);
            deferred->hasExplicitType = true;
            body.push_back(std::move(deferred));
            auto value = std::make_unique<LambdaExpressionNode>();
            auto parameter = std::make_unique<ParameterNode>();
            parameter->name = "v";
            parameter->type = basic("Int");
            value->arguments.push_back(std::move(parameter));
            Expr rhs = std::move(value);
            if (mode == "nested") rhs = std::make_unique<AssignmentExpressionNode>(nameNode("pending"), literal("Int"));
            body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("pending"), std::move(rhs)));
        } else if (mode == "unsafe") {
            body.push_back(std::make_unique<PrefixExpressionNode>("&", nameNode("n")));
        } else if (mode == "tuple") {
            auto pair = std::make_unique<TupleExpressionNode>();
            pair->elements.push_back(nameNode("n"));
            pair->elements.push_back(nameNode("n"));
            body.push_back(std::move(pair));
        } else if (mode == "borrow") {
            auto ref = [] { return std::make_unique<PrefixExpressionNode>("&", nameNode("n")); };
            body.push_back(std::make_unique<VariableDeclarationNode>("alias", nullptr, ref(), true));
            body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("alias"), ref()));
        } else {
            body.push_back(std::make_unique<VariableDeclarationNode>("a", nullptr, typed(generic("Array", {"Int"}))));
            body.push_back(std::make_unique<PrefixExpressionNode>("<-", nameNode("a")));
            auto lambda = std::make_unique<LambdaExpressionNode>();
            lambda->body = branch(nameNode("a"));
            body.push_back(std::move(lambda));
        }
        auto block = branch(std::move(function));
        diagnose(*block, mode == "nested" ? "cannot reassign immutable" : mode == "moved" ? "use of moved value" : "");
    }
}

void alternateTargets() {
    Scope scope;
    auto declare = [&](const std::string& name, T type) {
        auto fn = std::make_unique<FunctionSymbol>(name, std::move(type), nullptr, false, SymbolType::FUNCTION);
        require(scope.symbols.addSymbol(name, std::move(fn)), "function " + name);
    };
    for (std::string name : {"brokenPrimary", "brokenSecondary"}) {
        bool first = name == "brokenPrimary";
        declare(name, first ? basic("Int") : unarySignature(basic("Int")));
        declare(name, first ? unarySignature(basic("Int")) : basic("Int"));
        FunctionCallNode call;
        call.functionName = name;
        call.type = basic("Int");
        call.arguments.emplace_back(literal("Int"));
        frame::Bindings bindings;
        TypeChecker checker;
        checker.frameTargets = &bindings;
        checker.visit(call);
        require(!checker.hasErrors() && bindings.empty(), "overloaded call " + name);
        call.arguments.clear();
        diagnose(call, "no matching overload");
    }
    auto hidden = std::make_unique<Symbol>("Char", basic("Int"), nullptr, false, SymbolType::VARIABLE);
    require(scope.symbols.addSymbol("Char", std::move(hidden)), "shadow Char");
    FunctionCallNode local;
    local.functionName = "Char";
    local.type = basic("Unit");
    diagnose(local, "");
    require(local.type->getName() == "Unit", "shadowed conversion");
    declare("get", unarySignature(basic("Int")));
    PipelineCallNode stage;
    stage.functionName = "get";
    stage.type = basic("Int");
    stage.arguments.push_back(typed(generic("Dict", {"Int", "Int"})));
    auto named = std::make_unique<AssignmentExpressionNode>(nameNode("unexpected"), literal("Int"));
    named->isNamedArgument = true;
    stage.arguments.push_back(std::move(named));
    diagnose(stage, "named arguments need a function");
    ProgramNode module;
    auto cls = std::make_unique<ClassDeclarationNode>();
    cls->name = "MethodHolder";
    auto member = std::make_unique<FunctionDeclarationNode>();
    member->name = "unqualifiedMethod";
    auto body = std::make_unique<ClassBodyNode>();
    body->methods.emplace_back(std::move(member));
    cls->body = std::move(body);
    module.statements.push_back(std::move(cls));
    indexCallSignatures(&module);
    ClassSymbol owner("MethodHolder", nullptr, "");
    scope.symbols.saveCurrentSymbol();
    scope.symbols.setCurrentSymbol(owner);
    FunctionCallNode method;
    method.functionName = "unqualifiedMethod";
    method.type = basic("Unit");
    diagnose(method, "");
    scope.symbols.popCurrentSymbol();
    indexCallSignatures(nullptr);
}

void partialFields() {
    Scope scope;
    auto cls = std::make_unique<ClassSymbol>("PointFixture", nullptr, "");
    cls->isStruct = true;
    cls->fields["x"] = std::make_unique<Symbol>("x", basic("Int"), nullptr, true, SymbolType::FIELD);
    require(scope.symbols.addSymbol("PointFixture", std::move(cls)), "point");
    auto variable = std::make_unique<Symbol>("pt", std::make_unique<ClassType>("PointFixture"), nullptr, false, SymbolType::VARIABLE);
    require(scope.symbols.addSymbol("pt", std::move(variable)), "point local");
    auto field = std::make_unique<AccessFieldNode>(nameNode("pt"), nameNode("x"));
    AssignmentExpressionNode assign(std::move(field), literal("Int"));
    diagnose(assign, "");
    struct UnresolvedMember : AccessFieldNode {
        T getType() override { return nullptr; }
    };
    PrefixExpressionNode move("<-", std::make_unique<UnresolvedMember>());
    diagnose(move, "field access");
}

void stackWrites() {
    for (std::string mode : {"borrow", "capture", "closure"}) {
        FunctionDeclarationNode fn;
        fn.name = "stackWrite" + mode;
        fn.body = std::make_unique<BlockNode>();
        fn.returnType = basic("Unit");
        auto& body = fn.body->statements;
        auto next = tensor({2, 2});
        next->stackTensor = true;
        if (mode == "borrow") {
            auto param = std::make_unique<ParameterNode>();
            param->name = "buffer";
            param->type = std::make_unique<BorrowType>(next->getType(), false);
            fn.parameters.push_back(std::move(param));
            body.push_back(std::make_unique<AssignmentExpressionNode>(nameNode("buffer"), std::move(next)));
        } else {
            auto init = tensor({2, 2});
            init->stackTensor = true;
            body.push_back(std::make_unique<VariableDeclarationNode>("buffer", nullptr, std::move(init), true));
            if (mode == "capture") {
                auto lambda = std::make_unique<LambdaExpressionNode>();
                lambda->body = branch(std::make_unique<AssignmentExpressionNode>(nameNode("buffer"), std::move(next)));
                body.push_back(std::move(lambda));
            } else {
                body.push_back(std::make_unique<VariableDeclarationNode>("callback", nullptr, literal("Int")));
                auto call = std::make_unique<FunctionCallNode>();
                call->functionName = "callback";
                call->arguments.emplace_back(nameNode("buffer"));
                call->type = basic("Unit");
                body.push_back(std::move(call));
            }
        }
        diagnose(fn, mode == "capture" ? "unborrowed var" : mode == "borrow" ? "direct local binding" : "cannot escape");
    }
}

void unknownViews() {
    struct StaleIdentifier : IdentifierNode {
        T stale;
        StaleIdentifier(std::string name, T type) : IdentifierNode(name), stale(std::move(type)) {}
        T getType() override { return stale->clone(); }
    };
    for (std::string mode : {"address", "missing", "unknown", "empty", "wrong"}) {
        FunctionDeclarationNode fn;
        fn.name = "staleView" + mode;
        fn.returnType = basic("Unit");
        fn.body = std::make_unique<BlockNode>();
        fn.isUnsafe = mode == "address";
        auto& body = fn.body->statements;
        body.push_back(std::make_unique<VariableDeclarationNode>("data", nullptr, tensor({2, 3})));
        if (mode == "address") body.push_back(std::make_unique<PrefixExpressionNode>("&", nameNode("data")));
        auto access = std::make_unique<ArrayAccessNode>();
        access->array = nameNode("data");
        if (mode == "unknown") access->array = std::make_unique<StaleIdentifier>("data", basic("Int"));
        access->indices.emplace_back(std::make_unique<ArrayIndexSpec>());
        access->indices.front()->isSlice = true;
        if (mode == "missing") access->indices.emplace_back(nullptr);
        else {
            access->indices.emplace_back(std::make_unique<ArrayIndexSpec>());
            access->indices.back()->index = literal("Int");
        }
        auto view = std::make_unique<PrefixExpressionNode>("&", std::move(access));
        body.push_back(std::make_unique<VariableDeclarationNode>("view", nullptr, std::move(view)));
        if (mode == "empty" || mode == "wrong") {
            auto reduce = std::make_unique<FunctionCallNode>();
            reduce->functionName = "sum";
            reduce->type = basic("Int");
            reduce->arguments.push_back(std::make_unique<StaleIdentifier>("view", mode == "wrong" ? basic("Int") : generic("Tensor", {})));
            body.push_back(std::move(reduce));
        }
        diagnose(fn, mode == "address" ? "outstanding alias" : mode == "unknown" ? "local val constructor" :
                     mode == "missing" ? "" : "local read-only indexing");
    }
    Diagnostics output;
    TypeChecker checker;
    auto key = literal("Int");
    checker.checkDictKey(basic("Int").get(), key.get());
    checker.checkDictValue(nullptr, key.get(), "set element");
    require(!checker.hasErrors(), "defer dictionary compatibility until key and value types resolve");
}

void runtimeAxis() {
    auto matrix = tensor({2, 3});
    matrix->templateArgs[1] = std::make_unique<TensorAxisType>(TensorAxisType::Form::RuntimeValue, "rows");
    FunctionCallNode axis;
    axis.functionName = "addAxis";
    axis.type = basic("Unit");
    axis.arguments.emplace_back(std::move(matrix));
    axis.arguments.emplace_back(tensor({4}));
    axis.arguments.emplace_back(std::make_unique<ValueNode>("0", TokenType::INTEGER_LITERAL));
    diagnose(axis, "");
}

void incompleteIterationAndReturns() {
    struct IncompleteVector : ExpressionNode {
        T getType() override {
            auto result = generic("Vector", {});
            static_cast<GenericType*>(result.get())->typeArguments.push_back(nullptr);
            return result;
        }
    };
    ForStatementNode loop;
    loop.variable = "element";
    loop.iterableExpr = std::make_unique<IncompleteVector>();
    diagnose(loop, "cannot iterate over a value of type 'Vector[?]'");
    loop.iterableExpr = typed(std::make_unique<BorrowType>(generic("Array", {"Int"}), false));
    diagnose(loop, "");
    loop.iterableExpr = typed(std::make_unique<BorrowType>());
    diagnose(loop, "cannot iterate over a value");
    Scope scope;
    auto pending = std::make_unique<Symbol>("pendingReturn", nullptr, nullptr, false, SymbolType::VARIABLE);
    require(scope.symbols.addSymbol("pendingReturn", std::move(pending)), "return with unresolved binding");
    ReturnStatementNode result;
    result.expression = nameNode("pendingReturn");
    result.expression->type = basic("Int");
    diagnose(result, "");
    for (bool empty : {true, false}) {
        FunctionDeclarationNode fn;
        fn.name = empty ? "emptyContract" : "externalContract";
        fn.returnType = basic("Unit");
        fn.isExternal = !empty;
        if (empty) fn.body = std::make_unique<BlockNode>();
        else fn.body.reset();
        auto invalid = std::make_unique<ReturnStatementNode>();
        invalid->expression = literal("Int");
        fn.contracts = std::make_shared<ContractClauses>();
        fn.contracts->requiresClauses.push_back({std::move(invalid)});
        diagnose(fn, "must be a Bool condition");
    }
}

void collections() {
    PMapStatementNode map;
    map.variable = "item";
    map.backend = "bogus";
    diagnose(map, "unsupported pmap");
    ReduceStatementNode reduce;
    reduce.variable = "item";
    reduce.accumulatorVariable = "total";
    reduce.backend = "bogus";
    reduce.isParallel = true;
    diagnose(reduce, "unsupported preduce");
    FilterStatementNode filter;
    filter.variable = "item";
    diagnose(filter, "");
    IntRangeNode create;
    create.typeName = "Int";
    create.sizes.push_back(nullptr);
    create.sizes.push_back(literal("String"));
    diagnose(create, "Range bounds must be Int");
    UnaryExpressionNode dereference("*", literal("Int"));
    diagnose(dereference, "requires unsafe pointer");
    CastingExpressionNode cast;
    diagnose(cast, "casting expression");
    cast.expression = literal("Int");
    cast.typeNode = literal("Double");
    diagnose(cast, "");
}
}

void testChecker() {
    checkCopy();
    initializers();
    dictionary();
    flow();
    collections();
    calls();
    memoryChecks();
    methodMatrix();
    builtins();
    tensors();
    depthRecovery();
    loopCases();
    closures();
    higherOrderCalls();
    checkPatterns();
    partialNodes();
    inheritedFields();
    pipelineCases();
    writes();
    invalidViews();
    macroLimits();
    namedCalls();
    assignments();
    incompleteIterationAndReturns();
    incompleteCalls();
    additionalWrites();
    alternateTargets();
    partialFields();
    stackWrites();
    unknownViews();
    runtimeAxis();
    trackedFrames();
    moveEntries();
    deferredWrites();
    axisProofs();
    deferredAndStack();
    incompleteTypes();
    templateAndFrameChecks();
    tensorChanges();
}
