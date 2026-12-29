#include "call_resolution.h"
#include "compiler_session.h"
#include "symbol_table.h"
#include "interfaces.h"
#include "ArrayLiteralNode.h"
#include "BinaryExpressionNode.h"
#include "FunctionCallNode.h"
#include "IdentifierNode.h"
#include "IfStatementNode.h"
#include "ParameterNode.h"
#include "ProgramNode.h"
#include "UnaryExpressionNode.h"
#include "ValueNode.h"
#include <stdexcept>

namespace {
using namespace call_resolution;
using Node = std::unique_ptr<ASTNode>;

void require(bool result, const std::string& label) {
    if (!result) throw std::runtime_error("call resolution: " + label);
}

std::unique_ptr<Type> basic(const std::string& name) {
    return std::make_unique<BasicType>(name);
}

Node integer(const std::string& text = "17") {
    return std::make_unique<ValueNode>(text, TokenType::INTEGER_LITERAL);
}

Node text() {
    return std::make_unique<ValueNode>("value", TokenType::STRING_LITERAL);
}

struct Overloads {
    SymbolTable table;

    void add(std::unique_ptr<Type> parameter) {
        auto signature = std::make_unique<FunctionType>();
        signature->parameterTypes.push_back(std::move(parameter));
        signature->returnType = basic("Int");
        require(table.addSymbol("pick", std::make_unique<FunctionSymbol>("pick", std::move(signature),
                nullptr, false, SymbolType::FUNCTION)), "register overload");
    }

    void expect(Node argument, const std::string& expected, const std::string& label) {
        std::vector<Node> args;
        args.push_back(std::move(argument));
        auto hints = parameterHints(table, table.lookup("pick"), args);
        require(hints.size() == 1, label + " arity");
        require(expected.empty() ? !hints[0] : hints[0] && hints[0]->getName() == expected, label);
    }
};

void expressionHints() {
    Overloads choices;
    choices.add(basic("ui64"));
    choices.add(basic("String"));
    choices.expect(integer("4294967296"), "ui64", "large integer literal");
    choices.expect(text(), "String", "string literal");
    choices.expect(std::make_unique<ValueNode>("true", TokenType::BOOLEAN_LITERAL), "", "no viable overload");
    for (const auto* op : {"-", "+", "~"}) {
        choices.expect(std::make_unique<UnaryExpressionNode>(op, integer()), "ui64", op);
    }
    choices.expect(std::make_unique<UnaryExpressionNode>("!", integer()), "", "logical negation");
    choices.expect(std::make_unique<UnaryExpressionNode>("-", nullptr), "", "incomplete unary expression");
    choices.expect(std::make_unique<BinaryExpressionNode>(integer(), "+", integer()), "ui64", "integer sum");
    choices.expect(std::make_unique<BinaryExpressionNode>(integer(), "==", integer()), "", "comparison");
    choices.expect(std::make_unique<BinaryExpressionNode>(text(), "+", integer()), "", "string prefix");
    choices.expect(std::make_unique<BinaryExpressionNode>(integer(), "+", text()), "", "string suffix");

    auto branch = [](Node left, Node right) {
        auto node = std::make_unique<IfStatementNode>();
        node->thenBlock = std::make_unique<BlockNode>();
        node->elseBlock = std::make_unique<BlockNode>();
        if (left) node->thenBlock->statements.push_back(std::move(left));
        if (right) node->elseBlock->statements.push_back(std::move(right));
        return node;
    };
    choices.expect(std::make_unique<IfStatementNode>(), "", "missing then block");
    choices.expect(branch(nullptr, integer()), "", "empty then block");
    auto noElse = branch(integer(), nullptr);
    noElse->elseBlock.reset();
    choices.expect(std::move(noElse), "", "missing else block");
    choices.expect(branch(integer(), nullptr), "", "empty else block");
    choices.expect(branch(text(), integer()), "", "noninteger then arm");
    choices.expect(branch(integer(), text()), "", "noninteger else arm");
    choices.expect(branch(integer(), integer()), "ui64", "both arms are integers");
    choices.expect(nullptr, "", "missing argument");
    choices.expect(std::make_unique<IdentifierNode>("absent"), "", "unresolved name");
    choices.expect(std::make_unique<IdentifierNode>("item.field"), "", "defer field resolution");
    require(choices.table.addSymbol("item", std::make_unique<Symbol>("item", nullptr, nullptr, false,
            SymbolType::VARIABLE)), "register incomplete binding");
    choices.expect(std::make_unique<IdentifierNode>("item"), "", "binding awaiting inference");
    choices.table.lookup("item")->type = basic("String");
    choices.expect(std::make_unique<IdentifierNode>("item"), "String", "resolved binding");
    auto checked = std::make_unique<FunctionCallNode>();
    checked->type = basic("ui64");
    choices.expect(std::move(checked), "ui64", "use checked result without executing call");
}

void arrayHints() {
    Overloads arrays;
    arrays.add(std::make_unique<ArrayType>(basic("Int"), 0));
    arrays.add(basic("String"));
    arrays.expect(std::make_unique<ArrayLiteralNode>(), "array", "empty array contextual type");
    arrays.add(std::make_unique<ArrayType>(basic("String"), 0));
    arrays.expect(std::make_unique<ArrayLiteralNode>(), "", "array element types disagree");

    ProgramNode program;
    auto interface = std::make_unique<InterfaceDeclarationNode>();
    interface->name = "Sequence";
    program.statements.push_back(std::move(interface));
    require(lowerInterfaces(&program), "register interface");
    arrays.add(std::make_unique<ClassType>("Sequence"));
    arrays.expect(std::make_unique<ArrayLiteralNode>(), "", "multiple array candidates");
    Overloads interfaces;
    interfaces.add(std::make_unique<ClassType>("Sequence"));
    interfaces.add(basic("String"));
    interfaces.expect(std::make_unique<ArrayLiteralNode>(), "Sequence", "defer interface conformance");
}

void incompleteSignatures() {
    for (bool first : {false, true}) {
        Overloads choices;
        choices.add(first ? nullptr : basic("Int"));
        choices.add(first ? basic("Int") : nullptr);
        choices.expect(integer(), "", "missing parameter prevents consensus");
        Types args;
        args.push_back(basic("Int"));
        auto* selected = choices.table.lookupFunction("pick", args);
        require(selected && static_cast<FunctionType&>(*selected->type).parameterTypes.front(),
                "skip incomplete signature during selection");
    }
    require(conversionCost(nullptr, basic("Int"), Conversions::Implicit) < 0, "missing parameter type");
    require(conversionCost(basic("Int"), nullptr, Conversions::Contextual) < 0, "missing argument type");
    require(conversionCost(basic("Boolean"), basic("Bool"), Conversions::Implicit) == 3, "implicit boolean alias");
    require(conversionCost(basic("Boolean"), basic("Bool"), Conversions::Contextual) == 1, "contextual boolean alias");
}

void inferredResults() {
    TemplateSymbol symbol;
    symbol.typeParameters.emplace_back("T");
    auto declaration = std::make_unique<FunctionDeclarationNode>();
    declaration->returnType = basic("T");
    declaration->parameters.push_back(std::make_unique<ParameterNode>("value", basic("T")));
    symbol.declaration = std::move(declaration);
    FunctionCallNode call;
    Types arguments;
    arguments.push_back(nullptr);
    auto inferred = templateArguments(call, symbol, arguments);
    require(inferred.size() == 1 && !inferred.front(), "missing argument leaves template unbound");
    require(templateResult(symbol, inferred)->getKind() == Type::Kind::UNKNOWN, "unbound return type");
    require(templateResult(symbol, {})->getKind() == Type::Kind::UNKNOWN, "missing template argument list");
    arguments.front() = basic("Int");
    inferred = templateArguments(call, symbol, arguments);
    arguments.clear();
    require(templateResult(symbol, inferred)->getName() == "Int", "inferred result owns its type");
}
}

void testResolution() {
    tessera::CompilerSession session;
    expressionHints();
    arrayHints();
    incompleteSignatures();
    inferredResults();
}
