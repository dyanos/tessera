#include "all_ast.h"
#include "absolute_memory.h"
#include "codegen.h"
#include "enum_nodes.h"
#include "lexer.h"
#include "macro_typed.h"
#include "interfaces.h"
#include "checker_rules.h"
#include "sugar.h"
#include "enums.h"
#include "parser.h"
#include "type_checker.h"
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Node = std::unique_ptr<ASTNode>;

struct AbsentType : UnitNode {
    std::unique_ptr<Type> getType() override { return nullptr; }
};

struct Context {
    SymbolTable& table = tessera::currentSession().codegen().symbolTable;
    std::ostringstream errors;
    std::streambuf* previous = std::cerr.rdbuf(errors.rdbuf());
    TypeChecker checker;
    Context() { table.enterScope(); }
    ~Context() {
        std::cerr.rdbuf(previous);
        table.exitScope();
    }
    void expect(bool test, const std::string& label) {
        if (!test) throw std::runtime_error("checker pattern: " + label + ": " + errors.str());
    }
    void check(ASTNode& node, const std::string& message = {}) {
        node.accept(checker);
        expect(message.empty() ? !checker.hasErrors() : checker.hasErrors() &&
               errors.str().find(message) != std::string::npos, message.empty() ? "unexpected error" : message);
    }
};

Node integer() {
    return std::make_unique<ValueNode>("1", TokenType::INTEGER_LITERAL);
}

void incompleteTrees() {
    for (bool spec : {true, false}) {
        Context c;
        BlockNode body;
        body.isSpecification = spec;
        body.statements.push_back(nullptr);
        body.statements.push_back(integer());
        body.statements.push_back(std::make_unique<AbsentType>());
        c.check(body);
        c.expect(body.type && body.type->getName() == (spec ? "Unit" : "Int"), "block type");
    }
    {
        Context c;
        ProgramNode program;
        program.statements.push_back(nullptr);
        auto cls = std::make_unique<ClassDeclarationNode>();
        cls->name = "PatternContainer";
        cls->constructorParams.push_back(nullptr);
        cls->constructorParams.push_back(integer());
        auto body = std::make_unique<ClassBodyNode>();
        body->fields.push_back(nullptr);
        body->fields.push_back(integer());
        body->methods.push_back(nullptr);
        body->methods.push_back(integer());
        cls->body = std::move(body);
        program.statements.push_back(std::move(cls));
        c.check(program);
        c.expect(c.table.lookupClass("PatternContainer") != nullptr, "class registration");
    }
    {
        Context c;
        ClassDeclarationNode cls;
        cls.name = "PatternBody";
        cls.body = std::make_unique<BlockNode>();
        c.check(cls);
    }
    {
        Context c;
        ProgramNode program;
        for (auto name : {"DllImport", "CppImport", "CxxImport", "StaticLibraryImport"}) {
            auto attr = std::make_unique<AttributeNode>();
            auto call = std::make_unique<FunctionCallNode>();
            call->functionName = name;
            attr->expr = std::move(call);
            program.statements.push_back(std::move(attr));
        }
        c.check(program);
    }
    {
        Context c;
        Node missing;
        c.checker.coerceToInterface(missing, nullptr);
        c.expect(!missing, "absent interface source");
    }
    {
        Context c;
        ForStatementNode loop;
        loop.variable = "entry";
        loop.iterableExpr = std::make_unique<AbsentType>();
        loop.body = std::make_unique<BlockNode>();
        c.check(loop);
    }
}

void bindings() {
    {
        Context c;
        AssignmentNode empty;
        c.check(empty);
    }
    for (std::string name : {"Shared", "Weak", "Array", "Int"}) {
        Context c;
        std::vector<std::unique_ptr<Type>> args;
        args.push_back(std::make_unique<BasicType>("Int"));
        std::unique_ptr<Type> type = std::make_unique<BasicType>(name);
        if (name != "Int") type = std::make_unique<GenericType>(type, args);
        c.table.addSymbol("dest", std::make_unique<Symbol>("dest", std::move(type), nullptr, true, SymbolType::VARIABLE));
        AssignmentNode write("dest", integer());
        c.check(write, name == "Shared" || name == "Weak" ? "cannot be reassigned" : "");
    }
    {
        Context c;
        auto templ = std::make_unique<TemplateSymbol>();
        templ->name = "P";
        templ->templateParams.emplace_back("A");
        templ->templateParams.emplace_back("B");
        c.table.addSymbol("P", std::move(templ));
        UnknownType unresolved;
        c.checker.checkTemplateBounds("P", {});
        c.checker.checkTemplateBounds("P", {nullptr, &unresolved});
        c.expect(!c.checker.hasErrors(), "deferred template bounds");
        IdentifierNode id("P");
        c.check(id);
    }
    {
        Context c;
        auto report = c.checker.callReport();
        c.expect(!report.isShadowed("main"), "global symbol");
        report.error("same invalid call");
        report.error("same invalid call");
        c.expect(c.checker.getErrorCount() == 2 && c.errors.str().find("same invalid call") ==
                 c.errors.str().rfind("same invalid call"), "diagnostic deduplication");
    }
    {
        Context c;
        BlockNode body;
        auto variable = std::make_unique<VariableDeclarationNode>();
        variable->name = "mutableFixture";
        variable->isMutable = true;
        variable->initializer = integer();
        body.statements.push_back(std::move(variable));
        body.statements.push_back(std::make_unique<AssignmentNode>("mutableFixture", integer()));
        c.check(body);
    }
    for (auto name : {"foo/bar", "12:34"}) {
        Context c;
        IdentifierNode invalid(name);
        c.check(invalid, "undefined name");
    }
    for (bool known : {false, true}) {
        Context c;
        std::unique_ptr<Type> type;
        if (known) type = std::make_unique<BasicType>("Int");
        c.table.addSymbol("pending", std::make_unique<Symbol>("pending", std::move(type), nullptr, false, SymbolType::FUNCTION));
        IdentifierNode id("pending");
        c.check(id);
    }
}

Node tagged(std::unique_ptr<Type> type) {
    auto n = integer();
    n->type = std::move(type);
    return n;
}

struct UntypedValue : ValueNode {
    std::unique_ptr<Type> getType() override { return nullptr; }
};

void incompleteOperands() {
    for (bool left : {true, false}) {
        Context c;
        BinaryExpressionNode n;
        n.op = "<";
        (left ? n.left : n.right) = integer();
        c.checker.visitBinaryExpression(n);
        c.expect(!c.checker.hasErrors(), "incomplete expression");
        (left ? n.right : n.left) = std::make_unique<AbsentType>();
        c.checker.narrowFloatOperands(n);
        c.checker.visitBinaryExpression(n);
        c.expect(!c.checker.hasErrors(), "unresolved comparison");
    }
    {
        Context c;
        BinaryExpressionNode n;
        n.op = "<";
        n.left = tagged(std::make_unique<BasicType>("Bool"));
        n.right = integer();
        c.checker.visitBinaryExpression(n);
        c.expect(c.errors.str().find("cannot order") != std::string::npos, "Bool ordering");
    }
    for (bool missing : {true, false}) {
        Context c;
        BinaryExpressionNode n;
        n.op = "+";
        n.left = tagged(std::make_unique<ClassType>("PatternLeft"));
        if (missing) n.right = std::make_unique<AbsentType>();
        else n.right = tagged(std::make_unique<ClassType>("PatternRight"));
        c.checker.visitBinaryExpression(n);
        c.expect(!c.checker.hasErrors(), "unknown operator owner");
    }
    {
        Context c;
        AssignmentNode write("untyped", nullptr);
        c.table.addSymbol("untyped", std::make_unique<Symbol>("untyped", nullptr, nullptr, true, SymbolType::VARIABLE));
        c.check(write);
    }
    {
        Context c;
        IdentifierNode invalid("7/");
        c.check(invalid, "undefined name");
    }
    for (std::string method : {"filter", "map"}) {
        Context c;
        MethodCallNode n;
        n.object = tagged(std::make_unique<ArrayType>(std::make_unique<BasicType>("Int"), 3));
        n.methodName = method;
        n.arguments.push_back(std::make_unique<UntypedValue>());
        c.check(n, method == "map" ? "must produce a value" : "must return Boolean");
    }
    {
        Context c;
        MethodCallNode n;
        n.object = std::make_unique<AbsentType>();
        n.methodName = "pending";
        c.checker.checkMethodCall(n);
        c.expect(!c.checker.hasErrors(), "unresolved receiver");
    }
    {
        Context c;
        ForStatementNode loop;
        loop.variable = "loopItem";
        loop.iterableExpr = tagged(std::make_unique<ArrayType>(std::make_unique<BasicType>("Int"), 2));
        loop.body = std::make_unique<BlockNode>();
        loop.body->statements.push_back(std::make_unique<IfStatementNode>());
        c.check(loop);
    }
    for (int mode = 0; mode < 2; ++mode) {
        Context c;
        ForStatementNode loop;
        loop.variable = "pendingItem";
        if (mode == 0) loop.iterableExpr = tagged(std::make_unique<ArrayType>());
        if (mode == 1) loop.iterableExpr = tagged(std::make_unique<GenericType>());
        loop.body = std::make_unique<BlockNode>();
        c.check(loop, "cannot iterate");
    }
}

void contextualTypes() {
    Context c;
    auto tokens = Lexer("interface PatternA { def value(): Int; } interface PatternB { def value(): Int; }").tokenize();
    auto program = Parser(tokens).parse();
    c.expect(lowerInterfaces(program.get()), "interface registration");
    ClassType target("PatternA");
    auto targetClass = std::make_unique<ClassSymbol>("PatternA", nullptr, "");
    targetClass->isStruct = true;
    c.table.addSymbol("PatternA", std::move(targetClass));
    auto scalar = integer();
    c.checker.visitExpecting(scalar.get(), &target);
    ClassType complexType("Complex");
    c.checker.visitExpecting(scalar.get(), &complexType);
    c.expect(!c.checker.hasErrors(), "contextual scalar input");
    Node incomplete = std::make_unique<AbsentType>();
    c.checker.coerceToInterface(incomplete, &target);
    c.expect(!c.checker.hasErrors(), "deferred interface");
    auto other = tagged(std::make_unique<ClassType>("PatternB"));
    c.checker.coerceToInterface(other, &target);
    c.expect(c.errors.str().find("is not a") != std::string::npos, "unrelated interfaces");
    auto empty = std::make_unique<ProgramNode>();
    c.expect(lowerInterfaces(empty.get()), "clear interface fixtures");
}

void enumArguments() {
    Context c;
    auto tokens = Lexer("enum PatternLeaf { PatternZero } enum PatternBox<T> { PatternSome(x:T) }").tokenize();
    auto program = Parser(tokens).parse();
    c.expect(lowerEnums(program.get()), "enum fixtures");
    for (int mode = 0; mode < 7; ++mode) {
        Context probe;
        EnumConstructNode outer;
        outer.enumName = "PatternBox";
        outer.variantName = "PatternSome";
        auto inner = std::make_unique<EnumConstructNode>();
        inner->enumName = "PatternLeaf";
        inner->variantName = "PatternZero";
        if (mode == 0 || mode == 1) {
            if (mode == 1) outer.typeArguments.push_back(std::make_unique<BasicType>("Int"));
            outer.arguments.push_back(nullptr);
        } else {
            if (mode == 2) inner->type = std::make_unique<ClassType>("PatternLeaf");
            if (mode == 3) inner->typeArguments.push_back(std::make_unique<BasicType>("Int"));
            if (mode == 4) inner->enumName = "PatternMissing";
            if (mode == 6) {
                inner->enumName = "PatternBox";
                inner->variantName = "PatternSome";
                inner->arguments.push_back(integer());
            }
            outer.arguments.push_back(std::move(inner));
        }
        BasicType target("Int");
        probe.checker.visitExpecting(&outer, &target);
        if (mode == 0) probe.expect(probe.errors.str().find("cannot infer") != std::string::npos, "missing generic argument");
        else if (mode == 4) probe.expect(probe.errors.str().find("has no variant") != std::string::npos, "unknown enum");
        else probe.expect(!probe.checker.hasErrors() && outer.type, "resolved nested variant");
    }
    {
        Context probe;
        MatchExpressionNode m;
        m.expression = tagged(std::make_unique<ClassType>("PatternLeaf"));
        m.coalesce = true;
        m.cases.emplace_back(nullptr, integer());
        probe.check(m, "needs an Option or Result");
    }
    {
        Context probe;
        ValueNode regex("x", TokenType::REGEX_LITERAL);
        auto pattern = probe.checker.resolvePattern(&regex, nullptr);
        probe.expect(pattern && pattern->kind == PatternNode::Kind::Literal, "unresolved regex subject");
    }
    auto empty = std::make_unique<ProgramNode>();
    c.expect(lowerEnums(empty.get()), "reset enum fixtures");
}

void registration() {
    {
        Context c;
        auto tokens = Lexer("class PatternPoint(val p:(Int,Int)) {}").tokenize();
        auto p = Parser(tokens).parse();
        c.check(*p);
    }
    {
        Context c;
        auto tokens = Lexer("class PatternLegacy(val x:Int) {}").tokenize();
        auto p = Parser(tokens).parse();
        const bool strict = isStrictOwnership();
        setStrictOwnership(false);
        p->accept(c.checker);
        setStrictOwnership(strict);
        c.expect(!c.checker.hasErrors(), "legacy field");
    }
    {
        Context c;
        auto tokens = Lexer("struct PatternHolder(val x:box Int) {}").tokenize();
        auto p = Parser(tokens).parse();
        c.check(*p, "declare the owned field");
    }
    {
        Context c;
        auto tokens = Lexer("def patternIntrinsic(x: Tensor<Float, :_n>): Int = 1").tokenize();
        auto p = Parser(tokens).parse();
        auto& function = dynamic_cast<FunctionDeclarationNode&>(*dynamic_cast<ProgramNode&>(*p).statements.at(0));
        function.isIntrinsic = true;
        c.check(*p, "directly callable function");
    }
    {
        Context c;
        auto tokens = Lexer("def patternExternal(): Int = 1").tokenize();
        auto p = Parser(tokens).parse();
        auto& function = dynamic_cast<FunctionDeclarationNode&>(*dynamic_cast<ProgramNode&>(*p).statements.at(0));
        function.isExternal = true;
        c.check(*p);
    }
}

void checkerBoundaries() {
    Context c;
    EnumInfo info;
    info.typeParameters = {"T"};
    std::vector<std::unique_ptr<Type>> bound(1);
    ArrayType array(std::make_unique<BasicType>("T"), 1);
    BasicType scalar("Int");
    checker_rules::unifyEnumType(&array, &scalar, info, bound);
    c.expect(!bound.front(), "scalar cannot bind array element");
    checker_rules::unifyEnumType(&scalar, &scalar, info, bound);
    c.expect(!bound.front(), "concrete scalar leaves parameter unbound");
    ClassType boolean("Boolean"), flag("Bool"), real("Real"), large("Long"), named("Int");
    c.expect(checker_rules::isAssignableType(&boolean, &flag), "boolean aliases");
    c.expect(checker_rules::isAssignableType(&named, &scalar), "same type spelling");
    c.expect(checker_rules::isAssignableType(&real, &large), "numeric aliases");
    auto tokens = Lexer("struct PatternOwner(val item: box Int) {}").tokenize();
    auto program = Parser(tokens).parse();
    c.expect(lowerSugar(program.get()) && isMoveOnlyStruct("PatternOwner"), "owned struct");
    auto call = [] {
        auto n = std::make_unique<MethodCallNode>();
        n->methodName = "copy";
        n->object = tagged(std::make_unique<ClassType>("PatternOwner"));
        return n;
    };
    {
        Context first;
        auto n = call();
        first.checker.checkMethodCall(*n);
        first.expect(!first.checker.hasErrors(), "not yet registered");
    }
    auto owner = std::make_unique<ClassSymbol>("PatternOwner", nullptr, "");
    auto* cls = owner.get();
    c.table.addSymbol("PatternOwner", std::move(owner));
    {
        Context second;
        auto n = call();
        second.check(*n, "cannot copy a move-only struct");
    }
    cls->methods["copy"] = std::make_unique<FunctionSymbol>("copy", std::make_unique<FunctionType>(), nullptr, false, SymbolType::METHOD);
    auto n = call();
    c.checker.checkMethodCall(*n);
    c.expect(!c.checker.hasErrors(), "explicit copy");
}

struct InferredParameter : ParameterNode {
    std::unique_ptr<Type> getType() override { return std::make_unique<BasicType>("Int"); }
};

struct PendingFunction : UnitNode {
    std::unique_ptr<Type> getType() override {
        auto fn = std::make_unique<FunctionType>();
        fn->returnType = std::make_unique<BasicType>("Int");
        fn->parameterTypes.push_back(nullptr);
        return fn;
    }
};

void extraPatterns() {
    {
        Context c;
        auto cls = std::make_unique<ClassSymbol>("OwnedReceiver", nullptr, "");
        auto fn = std::make_unique<FunctionType>();
        fn->parameterTypes.push_back(std::make_unique<ClassType>("OwnedPart"));
        fn->returnType = std::make_unique<BasicType>("Int");
        cls->methods["put"] = std::make_unique<FunctionSymbol>("put", std::move(fn), nullptr, false, SymbolType::METHOD);
        c.table.addSymbol("OwnedReceiver", std::move(cls));
        MethodCallNode method;
        method.methodName = "put";
        method.object = tagged(std::make_unique<ClassType>("OwnedReceiver"));
        method.arguments.push_back(tagged(std::make_unique<ClassType>("OwnedPart")));
        c.checker.checkMethodCall(method);
        c.expect(!c.checker.hasErrors(), "owned method input");
    }
    for (std::string name : {"", "unknown", "Tensor", "Tensor$Double", "Other"}) {
        Context c;
        c.table.addSymbol("resource", std::make_unique<Symbol>("resource", std::make_unique<ClassType>("OwnedPart"), nullptr, true, SymbolType::VARIABLE));
        auto access = std::make_unique<ArrayAccessNode>();
        if (name == "unknown") access->array = std::make_unique<AbsentType>();
        else if (!name.empty()) access->array = tagged(std::make_unique<ClassType>(name));
        access->index = integer();
        AssignmentExpressionNode assign(std::move(access), std::make_unique<IdentifierNode>("resource"));
        assign.accept(c.checker);
        c.expect((c.errors.str().find("ownership transfer requires") == std::string::npos) == (name == "Tensor" || name == "Tensor$Double"), "tensor element transfer " + name);
    }
    {
        Context c;
        auto tokens = Lexer("def inferredReturn(): Int { return 1; return 2; }").tokenize();
        auto program = Parser(tokens).parse();
        auto& fn = dynamic_cast<FunctionDeclarationNode&>(*dynamic_cast<ProgramNode&>(*program).statements.at(0));
        fn.returnType.reset();
        c.check(fn);
    }
    {
        Context c;
        CallExpressionNode call;
        call.callee = std::make_unique<PendingFunction>();
        call.arguments.push_back(integer());
        c.check(call);
    }
    {
        Context c;
        ForStatementNode loop;
        loop.variable = "word";
        loop.tokenStream = integer();
        loop.body = std::make_unique<BlockNode>();
        c.check(loop);
    }
    {
        Context c;
        MatchExpressionNode match;
        match.expression = integer();
        match.cases.emplace_back(tagged(std::make_unique<BasicType>("Any")), integer());
        match.cases.emplace_back(std::make_unique<UnitNode>(), tagged(std::make_unique<BasicType>("Double")));
        c.check(match);
    }
    {
        Context c;
        auto tokens = Lexer("enum PatternPair { PatternBoth(a:Int,b:Int) } enum PatternTree { PatternBranch(x:PatternPair,y:Int) } def nestedWitness(x:PatternTree):Int = x match { case PatternBranch(PatternBoth(1,2),3) => 4 }").tokenize();
        auto p = Parser(tokens).parse();
        c.expect(lowerEnums(p.get()), "nested enum fixtures");
        c.check(*p, "PatternBranch(PatternBoth(_, _), _)");
        {
            Context probe;
            MatchExpressionNode match;
            match.expression = tagged(std::make_unique<ClassType>("PatternPair"));
            auto literal = std::make_unique<PatternNode>();
            literal->kind = PatternNode::Kind::Literal;
            literal->literal = integer();
            match.cases.emplace_back(std::move(literal), integer());
            auto partial = std::make_unique<PatternNode>();
            partial->kind = PatternNode::Kind::Variant;
            partial->tag = 0;
            partial->subpatterns.push_back(nullptr);
            match.cases.emplace_back(std::move(partial), integer());
            probe.check(match);
        }
        auto empty = std::make_unique<ProgramNode>();
        c.expect(lowerEnums(empty.get()), "clear nested enum fixtures");
    }
    {
        Context c;
        auto tokens = Lexer("enum Result { PatternOk }").tokenize();
        auto p = Parser(tokens).parse();
        c.expect(lowerEnums(p.get()), "nongeneric result");
        TryNode node;
        node.expression = tagged(std::make_unique<ClassType>("Result"));
        c.check(node, "returns a Result");
        {
            Context inner;
            auto source = Lexer("def resultCase(a:Result):Result { val b = a?; return a; }").tokenize();
            auto body = Parser(source).parse();
            inner.check(*body);
        }
        auto empty = std::make_unique<ProgramNode>();
        c.expect(lowerEnums(empty.get()), "clear nongeneric result");
    }
    {
        Context c;
        auto tokens = Lexer("class PendingFields(val x:Int) { val y = 1; }").tokenize();
        auto program = Parser(tokens).parse();
        auto& cls = dynamic_cast<ClassDeclarationNode&>(*dynamic_cast<ProgramNode&>(*program).statements.at(0));
        auto param = std::make_unique<InferredParameter>();
        param->name = "x";
        cls.constructorParams.at(0) = std::move(param);
        dynamic_cast<VariableDeclarationNode&>(*dynamic_cast<ClassBodyNode&>(*cls.body).fields.at(0)).type.reset();
        c.check(*program);
    }
    {
        Context c;
        BinaryExpressionNode op;
        op.op = "+";
        op.left = tagged(std::make_unique<ClassType>("PatternLeft"));
        op.right = std::make_unique<IdentifierNode>("obj.field");
        op.right->type = std::make_unique<ClassType>("PatternRight");
        c.checker.visitBinaryExpression(op);
        c.expect(c.checker.hasErrors() && c.errors.str().find("operator") != std::string::npos, "operator field transfer");
    }
    for (auto name : {"v", "m"}) {
        Context c;
        auto tokens = Lexer("def borrowedView(): Int { val m = new Tensor<Double,4,3>(0.0); val v = &m[0:2,1]; return 1; }").tokenize();
        auto program = Parser(tokens).parse();
        auto& fn = dynamic_cast<FunctionDeclarationNode&>(*dynamic_cast<ProgramNode&>(*program).statements.at(0));
        fn.body->statements.insert(fn.body->statements.begin() + 2, std::make_unique<AssignmentNode>(name, integer()));
        c.check(*program, "cannot assign a view");
    }
    {
        Context c;
        auto tokens = Lexer("def deferredReturn(): Int { return 1; }").tokenize();
        auto program = Parser(tokens).parse();
        auto& fn = dynamic_cast<FunctionDeclarationNode&>(*dynamic_cast<ProgramNode&>(*program).statements.at(0));
        dynamic_cast<ReturnStatementNode&>(*fn.body->statements.at(0)).expression = std::make_unique<AbsentType>();
        c.check(*program, "return expression");
    }
}

struct InlineStatements : BlockNode {
    void accept(ASTVisitor& visitor) override {
        for (auto& statement : statements) statement->accept(visitor);
    }
};

void scopeJoins() {
    for (bool loop : {true, false}) {
        Context c;
        BlockNode outer;
        auto branch = std::make_unique<InlineStatements>();
        auto variable = std::make_unique<VariableDeclarationNode>();
        variable->name = "branchItem";
        variable->initializer = tagged(std::make_unique<ClassType>("OwnedResource"));
        branch->statements.push_back(std::move(variable));
        auto transfer = std::make_unique<AssignmentExpressionNode>(std::make_unique<IdentifierNode>("dest"),
            std::make_unique<IdentifierNode>("branchItem"), "<-");
        branch->statements.push_back(std::move(transfer));
        auto receiver = std::make_unique<VariableDeclarationNode>();
        receiver->name = "dest";
        receiver->isMutable = true;
        receiver->initializer = tagged(std::make_unique<ClassType>("OwnedResource"));
        outer.statements.push_back(std::move(receiver));
        if (loop) outer.statements.push_back(std::make_unique<WhileStatementNode>(integer(), std::move(branch)));
        else outer.statements.push_back(std::make_unique<IfStatementNode>(integer(), std::move(branch)));
        c.check(outer);
    }
}

void macroCleanup() {
    Context c;
    c.expect(macros::registerTypedModule("typed macro patternPass(arg) { yield arg; }"), "patternPass");
    auto tokens = Lexer("def expandedDefaults(a:Int, b:Int, c:Int, d:Int, e:Int): Int = 1").tokenize();
    auto program = Parser(tokens).parse();
    auto& root = dynamic_cast<ProgramNode&>(*program);
    auto& fn = dynamic_cast<FunctionDeclarationNode&>(*root.statements.at(0));
    auto pass = std::make_unique<FunctionCallNode>();
    pass->functionName = "$typed_patternPass";
    pass->arguments.push_back(integer());
    root.statements.push_back(std::move(pass));
    for (size_t i = 0; i < fn.parameters.size(); ++i) {
        auto call = std::make_unique<FunctionCallNode>();
        call->functionName = "$expanded";
        call->type = std::make_unique<BasicType>("Int");
        if (i == 0) call->arguments.push_back(integer());
        else if (i < 4) {
            auto block = std::make_unique<BlockNode>();
            auto binding = std::make_unique<VariableDeclarationNode>();
            binding->name = "input";
            binding->type = std::make_unique<BasicType>("Int");
            if (i == 2) binding->initializer = integer();
            if (i == 1) block->statements.push_back(integer());
            else block->statements.push_back(std::move(binding));
            block->statements.push_back(std::make_unique<IdentifierNode>(i == 2 ? "other" : "input"));
            call->arguments.push_back(std::move(block));
        }
        dynamic_cast<ParameterNode&>(*fn.parameters[i]).defaultValue = std::move(call);
    }
    c.check(root);
    c.expect(dynamic_cast<ValueNode*>(root.statements.back().get()) != nullptr, "identity macro");
    for (size_t i = 0; i < fn.parameters.size(); ++i) {
        auto& slot = dynamic_cast<ParameterNode&>(*fn.parameters[i]).defaultValue;
        c.expect(dynamic_cast<FunctionCallNode*>(slot.get()) != nullptr, "expanded default");
    }
}

void parsedPatterns() {
    auto check = [](const std::string& source, const std::string& expected) {
        Context c;
        auto tokens = Lexer(source).tokenize();
        auto program = Parser(tokens).parse();
        c.check(*program, expected);
    };
    check("def patternForget(flag:Boolean, other:Tensor<Double,4,3>):Int { var m = new Tensor<Double,4,3>(0.0); if (flag) {} else { m <- other; }; return 1; }", "");
    check("def patternShapes(flag:Boolean):Int { var m = new Tensor<Double,4,3>(0.0); if (flag) { m <- new Tensor<Double,4,3>(0.0); } else { m <- new Tensor<Double,3,4>(0.0); }; return 1; }", "");
    check("def patternCapture():Int { val m = Tensor<Double,4,3>(); def nestedCapture():Int { val x = m[0,0]; return 1; } return 1; }", "a stack Tensor");
    check("def patternCapturedView():Int { val m = new Tensor<Double,4,3>(0.0); val v = &m[0:2,1]; def nestedView():Int { val x = v[1]; return 1; } return 1; }", "read-only indexing");
    check("def patternAddr(flag:Boolean):Int { var x = 1; if (flag) {} else { val a = &mut x; }; return 1; }", "");
    check("def patternEarly():Unit { return; return; }", "");
    check("def patternCopy():Int { val d = {1:2}; d.copy(1); return 1; }", "has no method");
    check("class PatternResource {}\nclass PatternConsumer { def take(x: PatternResource): Int = 1 }\ndef patternMethod(a: PatternConsumer, b: PatternResource): Int = a.take(b)", "");
    check("class PatternFailedOp {}\ntemplate<typename T> def operator +(a:PatternFailedOp,b:T):Int = 1\ndef operatorUse(a:PatternFailedOp):Int = a + 1\ndef badOperatorCall():Int = missingOperatorInput", "undefined name");
    check("class PatternRecord {}\ntemplate<typename T> def operator +(a: PatternRecord, b:T):Int = 1", "");
    check("def patternSlice(): Int { val m = new Tensor<Double,4,3>(0.0); val v = &m[0:2,1]; val w = v[0:1]; return 0; }", "tensor view requires");
    check("def patternViewIndex(): Int { val m = new Tensor<Double,4,3>(0.0); val v = &m[0:2,1]; val w = m[v]; return 0; }", "read-only indexing");
    check("def patternViewField(): Int { val m = new Tensor<Double,4,3>(0.0); val v = &m[0:2,1]; val w = v.x[0]; return 0; }", "read-only indexing");
    check("def shapeReference(a:Tensor<Int,:_n>):Int = 1\ndef badShapeCall(): Int { val f = shapeReference; return 0; }", "must be called directly");
    check("constexpr val unresolvedPattern = missingPattern", "undefined name");
    check("constexpr val patternCycle = patternCycle\nconstexpr val patternSkip = 1", "CE_CYCLE");
    check("def pendingPattern(n:Int):Int { val v:Int; n match { case 1 => { return 2; } }; return 1; }", "");
    check("def mixedPattern(n:Int):Int { val v:Int; n match { case 1 => { v = 1; } case _ => {} }; return 1; }", "match case result type mismatch");
    check("template<typename T> def tensorPattern(n:Int): Tensor<Int, :_x> = new Tensor<Int,2>(0)", "template signatures");
    check("def fixedPattern(x:ui8):String { return x; }", "incompatible integer return");
    check("def mutablePattern(x:&mut Int): &mut Int { return x; }", "");
    check("def readPattern(x:&mut Int): Int { return x; }", "cannot return the borrow");
    check("def dictPattern(): Obj { val d = {1:new Obj(1)}; val x = d[1]; return x; }", "cannot return an entry owned by a dictionary");
    check("def setPattern():Int { val s = {1,2}; val a = s + \"end\"; val b = \"begin\" + s; return 1; }", "");
    check("def setWrongPattern():Int { val s = {1,2}; val a = 1 + s; return 1; }", "not defined for sets");
}

void matchTypes() {
    for (int mode = 0; mode < 5; ++mode) {
        Context c;
        MatchExpressionNode m;
        m.expression = integer();
        m.coalesce = mode < 3;
        m.patternsResolved = mode == 0;
        if (mode != 1) {
            auto pattern = std::make_unique<PatternNode>();
            pattern->kind = PatternNode::Kind::Binding;
            pattern->name = "item";
            m.cases.emplace_back(std::move(pattern), std::make_unique<AbsentType>());
            m.normalizeCaseData();
            m.guards.front() = std::make_unique<AbsentType>();
        }
        m.cases.emplace_back(std::make_unique<UnitNode>(), integer());
        if (mode == 1) m.cases.clear();
        if (mode == 4) m.cases.emplace_back(std::make_unique<UnitNode>(), std::make_unique<AbsentType>());
        c.check(m, mode == 1 ? "" : "match case result type mismatch");
        c.expect(m.patternsResolved, "pattern normalization");
    }
    for (bool write : {false, true}) {
        Context c;
        tessmem::Operation op;
        op.write = write;
        op.region.type = "ui32";
        op.arguments.push_back(std::make_unique<AbsentType>());
        c.check(op, write ? "memory write requires" : "memory address must be");
    }
}
}

void testPatterns() {
    incompleteTrees();
    bindings();
    matchTypes();
    parsedPatterns();
    incompleteOperands();
    contextualTypes();
    enumArguments();
    registration();
    checkerBoundaries();
    extraPatterns();
    scopeJoins();
    macroCleanup();
}
