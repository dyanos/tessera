#include "enums.h"
#include "enum_nodes.h"
#include "parser.h"
#include "lexer.h"
#include "checker_rules.h"
#include "all_ast.h"
#include "type_checker.h"
#include "codegen.h"
#include "dict_support.h"
#include "tensor_shape.h"
#include "DictLiteralNode.h"
#include <iostream>
#include <sstream>

struct BindingTestAccess {
    using T = std::unique_ptr<Type>;
    using N = std::unique_ptr<ASTNode>;
    static T basic(const std::string& name) { return std::make_unique<BasicType>(name); }
    static T owner() { return std::make_unique<ClassType>("Resource"); }
    static N id(const std::string& name) { return std::make_unique<IdentifierNode>(name); }
    static void require(bool status, const std::string& test) {
        if (!status) throw std::runtime_error("bindings: " + test);
    }
    template<class Base>
    struct Fixed : Base {
        using Base::Base;
        T getType() override { return this->type ? this->type->clone() : nullptr; }
        void accept(ASTVisitor&) override {}
    };
    static N value(T type) {
        auto node = std::make_unique<Fixed<ExpressionNode>>();
        node->type = std::move(type);
        return node;
    }
    static T tensor(std::initializer_list<const char*> axes) {
        std::vector<T> args;
        args.push_back(basic("Real"));
        for (auto axis : axes) args.push_back(std::make_unique<TypeVariableType>(axis));
        return std::make_unique<GenericType>(basic("Tensor"), args);
    }
    static void add(std::string name, T type, SymbolType kind = SymbolType::VARIABLE) {
        auto& table = tessera::currentSession().codegen().symbolTable;
        require(table.addSymbol(name, std::make_unique<Symbol>(name, std::move(type), nullptr, true, kind)), name);
    }
    static void ownership() {
        {
            FunctionCallNode pending;
            TypeChecker macro;
            macro.pendingMacroResult = &pending;
            require(macro.missingInputContext() && macro.getErrorCount() == 1, "unresolved macro input");
            require(macro.missingInputContext() && macro.getErrorCount() == 1, "duplicate macro inference diagnostic");
        }
        TypeChecker c;
        c.exitOwnershipScope();
        require(!c.tryCompleteInitialization("unset"), "unknown binding cannot be initialized");
        c.declareOwnership("unset", nullptr);
        c.findOwnership("unset")->initialization = TypeChecker::Initialization::Pending;
        require(c.tryCompleteInitialization("unset"), "finish deferred initialization");
        require(!c.tryCompleteInitialization("unset"), "reject repeated initialization");
        c.declareOwnership("resource", owner());
        c.specificationDepth = 1;
        c.markMoved("resource");
        c.specificationDepth = 0;
        require(!c.findOwnership("resource")->moved, "specification moved local");
        c.markBorrowed("resource", true, nullptr);
        require(!c.findOwnership("resource")->borrows.empty(), "borrow in local scope");
        add("field", owner(), SymbolType::FIELD);
        require(c.isFieldPath(id("field").get()) && c.isFieldPath(id("x.z").get()), "field access");
        c.checkOwnedValueUse(nullptr, "null");
        c.checkOwnedValueUse(value(nullptr).get(), "unknown");
        setStrictOwnership(false);
        c.checkOwnedValueUse(id("x.z").get(), "unchecked");
        setStrictOwnership(true);
        require(!c.hasErrors(), "spurious ownership error");
        Fixed<AccessFieldNode> field;
        field.type = owner();
        field.field = id("field");
        field.base = value(basic("Int"));
        c.checkOwnedValueUse(&field, "unnamed receiver");
        require(c.hasErrors(), "owned field");
        for (auto method : {"get", "getOr", "valueAt"}) {
            TypeChecker check;
            Fixed<MethodCallNode> call;
            call.methodName = method;
            call.type = owner();
            check.checkOwnedValueUse(&call, method);
            require(!check.hasErrors(), "missing receiver");
            call.object = value(makeDictType(basic("Int").get(), owner().get()));
            check.checkOwnedValueUse(&call, method);
            require(check.hasErrors(), method);
        }
        Fixed<ArrayAccessNode> index;
        index.type = owner();
        c.checkOwnedValueUse(&index, "missing array");
        index.array = value(nullptr);
        c.checkOwnedValueUse(&index, "unknown array");
        auto checkArg = [&](N node, T expected) {
            std::vector<N> args;
            std::vector<T> types;
            args.push_back(std::move(node));
            types.push_back(std::move(expected));
            c.checkFunctionArguments(args, types, "sink");
        };
        checkArg(nullptr, nullptr);
        checkArg(value(nullptr), std::make_unique<FunctionType>());
        checkArg(value(basic("Int")), std::make_unique<FunctionType>());
        checkArg(value(nullptr), basic("Int"));
        checkArg(std::make_unique<Fixed<ArrayAccessNode>>(), std::make_unique<ArrayType>(basic("Int"), 1));
        checkArg(std::make_unique<Fixed<AccessFieldNode>>(), owner());
        auto local = std::make_unique<Fixed<IdentifierNode>>("resource");
        local->value = "resource";
        local->type = owner();
        checkArg(std::move(local), basic("Int"));
        c.reportError("Error (unterminated");
    }
    static void branchOwnership() {
        using Init = TypeChecker::Initialization;
        enum class Exit { Fallthrough, Return, Break, Continue };
        add("branchResource", owner());
        add("branchResult", basic("Int"));
        for (bool match : {false, true}) {
            for (auto exit : {Exit::Fallthrough, Exit::Return, Exit::Break, Exit::Continue}) {
                TypeChecker c;
                c.loopDepth = 1;
                c.loopExitStates.emplace_back();
                c.declareOwnership("branchResource", owner());
                c.declareOwnership("branchResult", basic("Int"));
                auto* result = c.findOwnership("branchResult");
                result->initialization = Init::Pending;
                result->declarationScope = c.ownershipScopes.size();
                auto first = std::make_unique<BlockNode>();
                first->statements.push_back(std::make_unique<PrefixExpressionNode>("<-", id("branchResource")));
                first->statements.push_back(std::make_unique<AssignmentExpressionNode>(id("branchResult"), value(basic("Int"))));
                if (exit == Exit::Return) first->statements.push_back(std::make_unique<Fixed<ReturnStatementNode>>());
                else if (exit == Exit::Fallthrough) first->statements.push_back(value(basic("Unit")));
                else first->statements.push_back(std::make_unique<LoopControlNode>(exit == Exit::Break));
                auto other = std::make_unique<BlockNode>();
                other->statements.push_back(id("branchResource"));
                other->statements.push_back(value(basic("Unit")));
                if (match) {
                    MatchExpressionNode node;
                    node.expression = value(basic("Int"));
                    node.cases.emplace_back(std::make_unique<ValueNode>("1", TokenType::INTEGER_LITERAL), std::move(first));
                    node.cases.emplace_back(nullptr, std::move(other));
                    c.visit(node);
                } else {
                    IfStatementNode node(value(basic("Boolean")), std::move(first), std::move(other));
                    c.visit(node);
                }
                const auto label = std::string(match ? "match" : "if") + " path " + std::to_string(static_cast<int>(exit));
                require(!c.hasErrors(), label + " independent arms");
                require(c.findOwnership("branchResource")->moved == (exit == Exit::Fallthrough || exit == Exit::Continue),
                        label + " move join");
                require(c.findOwnership("branchResult")->initialization == (exit == Exit::Fallthrough ? Init::Conditional : Init::Pending),
                        label + " initialization join");
                const auto& exits = c.loopExitStates.back();
                require(exits.size() == (exit == Exit::Break ? 1u : 0u), label + " loop exits");
                if (exit == Exit::Break) require(exits.front().back().at("branchResource").moved, label + " break move");
            }
        }
    }
    static void extraOwnedArgument() {
        TypeChecker c;
        auto resource = std::make_unique<Fixed<IdentifierNode>>("extraResource");
        resource->type = owner();
        std::vector<N> args;
        args.push_back(value(basic("Int")));
        args.push_back(std::move(resource));
        std::vector<T> params;
        params.push_back(basic("Int"));
        c.checkFunctionArguments(args, params, "sink");
        require(c.getErrorCount() == 1, "unmatched argument cannot transfer ownership implicitly");
    }
    static void expiredBindings() {
        TypeChecker c;
        c.declareOwnership("retained", owner());
        c.declareOwnership("expired", owner());
        c.enterOwnershipScope();
        c.declareOwnership("nested", owner());
        struct ExitingBody final : BlockNode {
            void accept(ASTVisitor& visitor) override {
                auto& checker = static_cast<TypeChecker&>(visitor);
                checker.findOwnership("expired")->moved = true;
                checker.findOwnership("retained")->moved = true;
                const auto branch = checker.ownershipScopes;
                checker.exitOwnershipScope();
                checker.ownershipScopes.back().erase("expired");
                checker.findOwnership("retained")->moved = false;
                checker.mergeMovedFrom(branch);
            }
        } body;
        c.visitLoopBody(&body, c.ownershipScopes.size());
        require(!c.findOwnership("expired") && !c.findOwnership("nested"), "expired bindings stay out of scope");
        require(c.findOwnership("retained")->moved && c.getErrorCount() == 1,
                "only the surviving moved binding repeats");
    }
    static void undefinedNames() {
        TypeChecker c;
        for (int column : {4, 4, 0}) {
            IdentifierNode missing("absentBinding");
            missing.line = 9;
            missing.column = column;
            missing.accept(c);
        }
        require(c.getErrorCount() == 2 && c.undefinedNameErrors == 3,
                "deduplicate diagnostics only at known source locations");
    }
    static void loopOwnership() {
        add("loopResource", owner());
        auto move = [] { return std::make_unique<PrefixExpressionNode>("<-", id("loopResource")); };
        for (bool isFor : {false, true}) {
            for (bool breaks : {false, true}) {
                TypeChecker c;
                c.declareOwnership("loopResource", owner());
                auto arm = std::make_unique<BlockNode>();
                arm->statements.push_back(move());
                arm->statements.push_back(std::make_unique<LoopControlNode>(breaks));
                auto body = std::make_unique<BlockNode>();
                body->statements.push_back(std::make_unique<IfStatementNode>(value(basic("Boolean")), std::move(arm)));
                if (isFor) {
                    ForStatementNode loop;
                    loop.variable = "index";
                    loop.isRange = true;
                    loop.body = std::move(body);
                    c.visit(loop);
                } else {
                    WhileStatementNode loop(value(basic("Boolean")), std::move(body));
                    c.visit(loop);
                }
                require(c.getErrorCount() == (breaks ? 0 : 1), "only continue can repeat a branch move");
                require(c.findOwnership("loopResource")->moved, "moves on loop exits must survive");
                require(c.loopDepth == 0 && c.loopExitStates.empty(), "loop exit state restored");
            }
        }
        for (bool breaks : {false, true}) {
            TypeChecker c;
            c.declareOwnership("loopResource", owner());
            auto condition = std::make_unique<BlockNode>();
            condition->statements.push_back(move());
            condition->statements.push_back(value(basic("Boolean")));
            auto body = std::make_unique<BlockNode>();
            body->statements.push_back(std::make_unique<LoopControlNode>(breaks));
            WhileStatementNode loop(std::move(condition), std::move(body));
            c.visit(loop);
            require(c.getErrorCount() == (breaks ? 0 : 1), "while condition move repeated only on continue");
        }
        TypeChecker c;
        c.declareOwnership("loopResource", owner());
        const auto outer = c.ownershipScopes.size();
        c.enterOwnershipScope();
        c.declareOwnership("loopResource", owner());
        BlockNode body;
        body.statements.push_back(move());
        c.visitLoopBody(&body, outer);
        require(!c.hasErrors() && c.findOwnership("loopResource")->moved, "fresh iteration binding");
        c.exitOwnershipScope();
        require(!c.findOwnership("loopResource")->moved, "shadowed outer binding");
    }
    static void scopedLookup() {
        SymbolTable table;
        auto outer = std::make_unique<NamespaceSymbol>("example");
        outer->variables["value"] = std::make_unique<Symbol>("value", basic("Int"), nullptr, false, SymbolType::VARIABLE);
        auto* member = outer->variables.at("value").get();
        auto* original = outer.get();
        require(table.addSymbol("example", std::move(outer)), "outer namespace");
        require(table.lookup("example.value") == member && !table.lookup("example.missing"), "qualified lookup");
        auto exact = std::make_unique<ClassSymbol>("example.Item", nullptr, "");
        auto* type = exact.get();
        require(table.addSymbol("example.Item", std::move(exact)), "qualified class");
        table.enterScope();
        require(table.lookup("example") == original, "outer fallback");
        auto local = std::make_unique<Symbol>("example", basic("Int"), nullptr, false, SymbolType::VARIABLE);
        auto* shadow = local.get();
        require(table.addSymbol("example", std::move(local)), "local binding");
        require(table.lookup("example") == shadow && !table.lookup("example.value"), "shadowed namespace");
        require(table.lookup("example.Item") == type, "exact qualified class precedence");
        table.exitScope();
        require(table.lookup("example") == original && table.lookup("example.value") == member, "restore outer binding");
    }
    static void lifetimes() {
        for (std::string name : {"t.x", "t.y", "t.z", "t.w", "t.extra"}) {
            TypeChecker c;
            ClassInstanceCreationNode stack;
            auto use = id(name);
            c.tensorLifetimeUses[use.get()] = &stack;
            c.checkTensorLifetimes(*use);
            require(c.hasErrors() == (name == "t.extra"), name);
            PrefixExpressionNode borrowed("&", std::move(use));
            c.checkTensorLifetimes(borrowed);
            require(c.hasErrors(), "borrowed component");
        }
        for (int mode = 0; mode < 7; ++mode) {
            TypeChecker c;
            ClassInstanceCreationNode stack;
            FunctionCallNode fn;
            FunctionSymbol target;
            FunctionDeclarationNode decl;
            fn.arguments.push_back(id("other"));
            fn.arguments.push_back(id("t"));
            c.tensorLifetimeUses[fn.arguments.back().get()] = &stack;
            c.tensorBorrowCalls[&fn] = &target;
            if (mode) c.tensorBorrowTargets[&target] = &decl;
            if (mode >= 2) {
                decl.parameters.push_back(id("other"));
                auto param = std::make_unique<ParameterNode>();
                if (mode == 3) param->type = basic("Int");
                if (mode == 4) param->type = std::make_unique<BorrowType>(basic("Int"), false);
                if (mode >= 5) param->type = std::make_unique<BorrowType>(tensor({"2"}), false);
                if (mode == 2) decl.parameters.push_back(id("bad"));
                else decl.parameters.push_back(std::move(param));
            }
            c.checkTensorLifetimes(fn);
            require(c.hasErrors() == (mode < 5), "tensor argument " + std::to_string(mode));
        }
        for (int mode = 0; mode < 4; ++mode) {
            TypeChecker c;
            ClassInstanceCreationNode stack;
            auto t = id("t");
            c.tensorLifetimeUses[t.get()] = &stack;
            if (mode < 2) {
                AccessFieldNode field;
                field.base = std::move(t);
                field.field = mode ? id("w") : value(nullptr);
                c.checkTensorLifetimes(field);
                require(c.hasErrors() == !mode, "component access");
            } else {
                auto index = std::make_unique<ArrayAccessNode>();
                index->createsView = mode == 2;
                if (mode == 2) index->index = std::move(t);
                else index->array = std::move(t);
                PrefixExpressionNode borrowed("&", std::move(index));
                c.checkTensorLifetimes(borrowed);
                require(c.hasErrors(), "invalid tensor borrow");
            }
        }
    }
    static void shapes() {
        TypeChecker c;
        c.declareOwnership("n", basic("Int"));
        c.shapeScopeStart = 1;
        c.setShapeBinding("n", nullptr, nullptr, true);
        c.shapeScopeStart = 0;
        c.setShapeBinding("n", nullptr, nullptr, true);
        for (auto s : {"", "a", "2"}) {
            ValueNode v(s, TokenType::INTEGER_LITERAL);
            v.type = basic("String");
            c.setShapeBinding("n", basic("Int").get(), &v, true);
        }
        require(!c.findShapeBinding("n"), "absent symbol");
        add("n", basic("Int"));
        c.setShapeBinding("n", basic("Int").get(), nullptr, true);
        c.changeShapeBinding("n", nullptr, true);
        add("noType", nullptr);
        add("member", basic("Int"), SymbolType::FIELD);
        add("wrongKind", basic("Int"), SymbolType::METHOD);
        for (auto name : {"n", "noType", "member", "wrongKind"}) {
            ClassInstanceCreationNode ctor;
            ctor.className = "Tensor";
            ctor.templateArgs.push_back(basic("Real"));
            ctor.templateArgs.push_back(std::make_unique<TensorAxisType>(TensorAxisType::Form::RuntimeReference, name));
            c.checkTensorConstructor(ctor);
            require(bool(c.provenTensor(&ctor)) == (std::string(name) == "n" || std::string(name) == "member"), name);
        }
        Fixed<ClassInstanceCreationNode> ctor;
        ctor.templateArgs.push_back(basic("Real"));
        ctor.templateArgs.push_back(basic("bad"));
        c.checkTensorConstructor(ctor);
        ClassInstanceCreationNode malformed;
        malformed.className = "Tensor";
        malformed.templateArgs = std::move(ctor.templateArgs);
        c.checkTensorConstructor(malformed);
        require(!c.provenTensor(&malformed), "unproven dimension");
        FunctionCallNode call;
        FunctionType sig;
        sig.parameterTypes.push_back(basic("Int"));
        sig.parameterTypes.push_back(tensor({"2"}));
        static_cast<GenericType&>(*sig.parameterTypes.back()).typeArguments.back() =
            std::make_unique<TensorAxisType>(TensorAxisType::Form::Symbol, ":_n");
        sig.returnType = basic("Int");
        TypeChecker calls;
        calls.checkTensorCall(call, sig, nullptr);
        require(calls.hasErrors(), "missing tensor argument");
        call.arguments.push_back(value(basic("Int")));
        call.arguments.push_back(value(tensor({"2"})));
        c.rememberTensor(call.arguments.back().get(), tensor({"2"}));
        c.checkTensorCall(call, sig, nullptr);
        require(call.type && call.type->isIntegerTy(), "scalar return");
    }
    static void operators() {
        TypeChecker c;
        auto& cg = tessera::currentSession().codegen();
        ClassType cls("Outer$Int$Long");
        UnknownType unknown;
        BasicType arg("Int");
        require(c.checkClassOperatorOperand("+", nullptr, &arg) &&
                c.checkClassOperatorOperand("+", &cls, nullptr) &&
                c.checkClassOperatorOperand("+", &cls, &unknown), "pending overload");
        auto record = std::make_unique<ClassSymbol>(cls.getName(), nullptr, "");
        auto& method = record->methods["operator+"];
        require(cg.symbolTable.addSymbol(cls.getName(), std::move(record)), "register operator");
        require(c.checkClassOperatorOperand("+", &cls, &arg), "missing symbol");
        for (int mode = 0; mode < 7; ++mode) {
            auto signature = std::make_unique<FunctionType>();
            if (mode == 1 || mode == 3 || mode == 4) signature->parameterTypes.push_back(owner());
            if (mode > 1) signature->parameterTypes.push_back(mode == 5 ? nullptr : basic(mode == 6 ? "Double" : "String"));
            method = std::make_unique<Symbol>("operator+", mode ? T(std::move(signature)) : basic("Int"),
                    mode == 1 || mode == 3 ? cg.mainFunction : nullptr, false, SymbolType::METHOD);
            require(c.checkClassOperatorOperand("+", &cls, &arg) == (mode != 2 && mode != 3), "overload " + std::to_string(mode));
        }
        ClassType namedInt("Int");
        require(c.checkClassOperatorOperand("+", &cls, &namedInt), "numeric widening");
        auto function = std::make_unique<FunctionDeclarationNode>();
        function->name = "operator+";
        auto param = std::make_unique<ParameterNode>();
        param->type = basic("Int");
        function->parameters.push_back(std::move(param));
        c.operatorInstances.push_back(std::move(function));
        bool ambiguous = false;
        require(c.matchOperatorTemplate("operator+", arg, nullptr, ambiguous), "cached unary");
        require(!c.matchOperatorTemplate("operator+", cls, nullptr, ambiguous), "wrong unary");
        require(!c.matchOperatorTemplate("operator+", cls, &arg, ambiguous), "wrong arity");
        for (std::string op : {"+", "&&", "||", "<<"}) {
            BinaryExpressionNode missing(nullptr, op, nullptr);
            missing.type = basic("Boolean");
            c.visit(missing);
            BinaryExpressionNode left(nullptr, op, value(basic("Int")));
            BinaryExpressionNode right(value(basic("Int")), op, nullptr);
            left.type = basic("Boolean");
            right.type = basic("Boolean");
            c.visit(left);
            c.visit(right);
        }
        for (std::string name : {"Int", "Float", "Real", "String", "i32", ""}) {
            for (bool reverse : {false, true}) {
                TypeChecker check;
                auto scalar = value(name.empty() ? nullptr : basic(name));
                auto matrix = value(tensor({"2","2"}));
                check.rememberTensor(matrix.get(), tensor({"2","2"}));
                check.tensorLifetimeUses[matrix.get()] = matrix.get();
                BinaryExpressionNode node(std::move(matrix), "+", std::move(scalar));
                if (reverse) std::swap(node.left, node.right);
                check.visit(node);
                if (name == "Int" || name == "Float" || name == "Real")
                    require(bool(check.provenTensor(&node)), "tensor with scalar");
            }
        }
        for (std::string op : {"+", "<<"}) {
            for (bool reverse : {false, true}) {
                BinaryExpressionNode expr(value(basic("i32")), op, value(basic("String")));
                if (reverse) std::swap(expr.left, expr.right);
                TypeChecker check;
                check.visit(expr);
                require(check.hasErrors() == (op == "<<"), "fixed integer " + op);
            }
        }
    }
    static void enumBindings() {
        auto tokens = Lexer("enum BindBox<T> { Vacant, Fill(item:T), Twice(first:T,second:T), CountOnly(n:Int) }").tokenize();
        auto program = Parser(tokens).parse();
        require(lowerEnums(program.get()), "binding fixture");
        for (auto& item : static_cast<ProgramNode&>(*program).statements)
            if (auto* templ = dynamic_cast<TemplateDeclarationNode*>(item.get())) checker_rules::ensureTemplateSymbol(*templ);
        auto variant = [](std::string name) {
            auto node = std::make_unique<EnumConstructNode>();
            node->enumName = "BindBox";
            node->variantName = name;
            return node;
        };
        auto& info = *findEnum("BindBox");
        std::vector<T> args;
        args.push_back(basic("Int"));
        auto concrete = std::make_unique<ClassType>(enumInstanceClass(info, args));
        auto signature = std::make_unique<FunctionType>();
        signature->parameterTypes.push_back(concrete->clone());
        signature->returnType = concrete->clone();
        add("bindBoxCall", std::move(signature));
        auto noResult = std::make_unique<FunctionType>();
        add("bindNoResult", std::move(noResult));
        auto unrelated = std::make_unique<FunctionType>();
        unrelated->returnType = basic("Int");
        add("bindReturnsInt", std::move(unrelated));
        auto call = [](std::string name) {
            auto node = std::make_unique<FunctionCallNode>();
            node->functionName = name;
            return node;
        };
        for (int test = 0; test < 6; ++test) {
            TypeChecker check;
            FunctionDeclarationNode fn;
            fn.name = "checkPending" + std::to_string(test);
            fn.returnType = basic("Void");
            fn.body = std::make_unique<Fixed<BlockNode>>();
            fn.body->type = basic("Void");
            auto& statements = fn.body->statements;
            auto local = std::make_unique<VariableDeclarationNode>("pending", nullptr, variant("Vacant"));
            auto* pending = local.get();
            statements.push_back(std::move(local));
            auto isField = std::make_unique<VariableDeclarationNode>("shadow", nullptr, variant("Vacant"));
            isField->isField = true;
            statements.push_back(std::move(isField));
            auto missingEnum = variant("Vacant");
            missingEnum->enumName = "Other";
            statements.push_back(std::make_unique<VariableDeclarationNode>("badType", nullptr, std::move(missingEnum)));
            statements.push_back(std::make_unique<VariableDeclarationNode>("badCase", nullptr, variant("Bogus")));
            auto emptyReturn = std::make_unique<ReturnStatementNode>();
            statements.push_back(std::move(emptyReturn));
            auto nullType = std::make_unique<VariableDeclarationNode>("unspecified", nullptr, id("pending"));
            nullType->hasExplicitType = true;
            statements.push_back(std::move(nullType));
            auto assign = [&](N rhs) {
                statements.push_back(std::make_unique<AssignmentNode>("pending", std::move(rhs)));
            };
            statements.push_back(std::make_unique<AssignmentNode>("other", id("other")));
            auto expr = std::make_unique<AssignmentExpressionNode>();
            expr->left = id("other");
            expr->right = id("other");
            statements.push_back(std::move(expr));
            statements.push_back(std::make_unique<LambdaExpressionNode>());
            statements.push_back(std::make_unique<VariableDeclarationNode>("alias", nullptr, id("pending")));
            auto typed = std::make_unique<VariableDeclarationNode>("typed", basic("Int"), id("other"));
            typed->hasExplicitType = true;
            statements.push_back(std::move(typed));
            for (auto op : {"&", "&mut", "<-", "-"}) {
                auto ret = std::make_unique<ReturnStatementNode>();
                ret->expression = std::make_unique<PrefixExpressionNode>(op, id("other"));
                statements.push_back(std::move(ret));
            }
            auto wrong = call("bindBoxCall");
            wrong->arguments.push_back(id("other"));
            wrong->arguments.push_back(id("pending"));
            statements.push_back(std::move(wrong));
            assign(call("notRegistered"));
            assign(call("bindNoResult"));
            assign(call("bindReturnsInt"));
            assign(id("other"));
            auto unknown = variant("Invalid");
            unknown->enumName = "NoSuchEnum";
            assign(std::move(unknown));
            assign(variant("Invalid"));
            assign(variant("Fill"));
            assign(variant("Vacant"));
            auto count = variant("CountOnly");
            count->arguments.push_back(value(basic("Int")));
            assign(std::move(count));
            for (int i = 0; i < 4; ++i) {
                auto filled = variant("Fill");
                if (!i) filled->arguments.push_back(nullptr);
                else if (i == 1) filled->arguments.push_back(value(nullptr));
                else if (i == 2) filled->arguments.push_back(value(std::make_unique<UnknownType>()));
                else filled->arguments.push_back(value(basic("Real")));
                assign(std::move(filled));
            }
            if (test == 1) assign(call("bindBoxCall"));
            if (test == 2) {
                auto twice = variant("Twice");
                twice->arguments.push_back(value(basic("Int")));
                twice->arguments.push_back(value(basic("Int")));
                assign(std::move(twice));
            }
            if (test == 3) {
                auto explicitType = variant("Vacant");
                explicitType->typeArguments.push_back(basic("Int"));
                assign(std::move(explicitType));
            }
            if (test == 4) {
                auto consume = call("bindBoxCall");
                consume->arguments.push_back(id("pending"));
                statements.push_back(std::move(consume));
            }
            if (test == 5) {
                auto alias = std::make_unique<VariableDeclarationNode>("alias", concrete->clone(), id("pending"));
                alias->hasExplicitType = true;
                statements.push_back(std::move(alias));
            }
            check.visit(fn);
            require(pending->hasExplicitType == (test != 0), "pending inference " + std::to_string(test));
            if (test) require(pending->type->getName() == concrete->getName(), "inferred enum type");
        }
    }
    static void additional() {
        using namespace checker_rules;
        require(collectionElementType(std::make_unique<ArrayType>())->getKind() == Type::Kind::UNKNOWN, "untyped array");
        for (auto name : {"Int", "Float"}) {
            BinaryExpressionNode binary(value(basic(name)), "+", value(basic(name)));
            require(narrowDoubleLiteralsToFloat(&binary, false), "float operand");
        }
        require(returnTypeMatches(std::make_unique<ClassType>("Real"), basic("Double")), "real alias");
        T fnType = std::make_unique<FunctionType>();
        require(!invalidInitializer(fnType, nullptr), "unknown initializer");
        invalidInitializer(fnType, basic("Int"));
        require(!invalidInitializer(std::make_unique<ClassType>("Bool"), basic("Boolean")), "Bool alias");
        require(!invalidInitializer(std::make_unique<ClassType>("Boolean"), basic("Bool")), "Boolean alias");
        require(!invalidInitializer(std::make_unique<ClassType>("Long"), basic("Int")), "Long alias");
        require(!invalidInitializer(std::make_unique<ClassType>("Real"), basic("Double")), "real literal");
        require(!invalidInitializer(std::make_unique<ClassType>("Nat"), std::make_unique<ClassType>("Int")), "Nat alias");
        require(!invalidInitializer(std::make_unique<ClassType>("Nat"), basic("Nat")), "Nat literal");
        require(!invalidInitializer(tensor({"2"}), tensor({"3"})), "shape-independent initializer");
        invalidInitializer(tensor({"2"}), basic("String"));
        invalidInitializer(basic("Double"), basic("Float"));
        invalidInitializer(basic("Float"), basic("Int"));
        for (int mode = 0; mode < 5; ++mode) {
            TypeChecker c;
            BinaryExpressionNode product(value(tensor({"2","3"})), "@", value(tensor({"4","5"})));
            if (mode) c.rememberTensor(product.left.get(), mode == 2 ? tensor({"2"}) : tensor({"2","3"}));
            if (mode != 1) c.rememberTensor(product.right.get(), mode == 3 ? tensor({"3"}) : tensor({"4","5"}));
            c.visit(product);
            require(!c.provenTensor(&product), "unproven product");
        }
        TypeChecker partial;
        BinaryExpressionNode missing(value(tensor({"2"})), "+", nullptr);
        missing.type = basic("Real");
        partial.tensorLifetimeUses[missing.left.get()] = missing.left.get();
        partial.rememberTensor(missing.left.get(), tensor({"2"}));
        partial.visit(missing);
        require(!partial.provenTensor(&missing), "incomplete sum");
        for (int mode = 0; mode < 2; ++mode) {
            TypeChecker c;
            FunctionDeclarationNode fn;
            fn.name = "shapeFn" + std::to_string(mode);
            fn.isIntrinsic = mode == 1;
            fn.returnType = basic("Void");
            auto param = std::make_unique<ParameterNode>();
            param->name = "matrix";
            param->type = tensor({"2"});
            static_cast<GenericType&>(*param->type).typeArguments.back() =
                std::make_unique<TensorAxisType>(TensorAxisType::Form::Symbol, ":_n");
            fn.parameters.push_back(std::move(param));
            c.visit(fn);
            require(c.hasErrors(), "shape signature requires body");
        }
        for (int mode = 0; mode < 2; ++mode) {
            TypeChecker c;
            VariableDeclarationNode local("deferred" + std::to_string(mode), basic("Int"), nullptr);
            local.isField = mode == 1;
            local.isMutable = mode == 0;
            local.hasExplicitType = true;
            c.visit(local);
            require(c.hasErrors(), "invalid deferred declaration");
        }
        for (int mode = 0; mode < 2; ++mode) {
            TypeChecker c;
            auto construct = std::make_unique<Fixed<ClassInstanceCreationNode>>();
            construct->className = "Tensor";
            construct->type = tensor({"2"});
            construct->stackTensor = true;
            VariableDeclarationNode t("stack" + std::to_string(mode), tensor({"2"}), std::move(construct));
            t.isField = mode == 1;
            t.hasExplicitType = true;
            c.visit(t);
            require(!c.allowedStackTensor, "stack permission leaked");
        }
        {
            TypeChecker c;
            auto dict = std::make_unique<Fixed<MethodCallNode>>();
            dict->object = value(makeDictType(basic("Int").get(), owner().get()));
            dict->methodName = "get";
            dict->type = owner();
            VariableDeclarationNode field("dictField", owner(), std::move(dict));
            field.isField = true;
            c.visit(field);
            require(c.hasErrors(), "dictionary entry stored as field");
        }
        {
            TypeChecker c;
            auto truth = std::make_unique<ValueNode>("true", TokenType::BOOLEAN_LITERAL);
            VariableDeclarationNode local("truth", basic("Boolean"), std::move(truth));
            local.isConstexpr = true;
            local.isField = true;
            c.visit(local);
            require(!c.hasErrors(), "boolean constant");
        }
        {
            TypeChecker c;
            FunctionDeclarationNode fn;
            fn.name = "unknownParam";
            fn.parameters.push_back(value(basic("Int")));
            auto parameter = std::make_unique<Fixed<ParameterNode>>();
            parameter->name = "deferredType";
            fn.parameters.push_back(std::move(parameter));
            fn.returnType = basic("Int");
            c.visit(fn);
            require(c.ownershipScopes.empty(), "incomplete parameter scope");
        }
        auto block = [](std::string name) {
            auto result = std::make_unique<Fixed<BlockNode>>();
            result->type = basic(name);
            return result;
        };
        for (int mode = 0; mode < 5; ++mode) {
            TypeChecker c;
            auto branch = std::make_unique<Fixed<IfStatementNode>>();
            branch->type = std::make_unique<UnknownType>();
            if (mode & 1 || mode == 4) branch->thenBlock = block("Int");
            if (mode > 1) branch->elseBlock = block(mode == 4 ? "String" : "Int");
            VariableDeclarationNode local("branch" + std::to_string(mode), nullptr, std::move(branch));
            c.visit(local);
            require(mode ? local.type->isIntegerTy() : local.type->getKind() == Type::Kind::UNKNOWN, "conditional inference");
        }
        for (int mode = 0; mode < 2; ++mode) {
            TypeChecker c;
            auto match = std::make_unique<Fixed<MatchExpressionNode>>();
            if (mode) {
                match->cases.emplace_back(nullptr, nullptr);
                match->cases.emplace_back(nullptr, value(nullptr));
                match->cases.emplace_back(nullptr, value(basic("Int")));
                auto field = std::make_unique<Fixed<IdentifierNode>>("x.y");
                field->type = owner();
                match->cases.emplace_back(nullptr, std::move(field));
            }
            VariableDeclarationNode local("cases" + std::to_string(mode), nullptr, std::move(match));
            c.visit(local);
            require(mode ? local.type->isIntegerTy() : local.type->getKind() == Type::Kind::UNKNOWN, "match inference");
        }
        TypeChecker check;
        VariableDeclarationNode unresolved("unresolved", std::make_unique<UnknownType>(), value(basic("Int")));
        unresolved.hasExplicitType = true;
        check.visit(unresolved);
        require(unresolved.type->isIntegerTy(), "resolved declaration");
        for (int mode = 0; mode < 5; ++mode) {
            TypeChecker c;
            FunctionDeclarationNode fn;
            fn.name = "bindReturn" + std::to_string(mode);
            fn.body = block("Int");
            fn.contracts = std::make_shared<ContractClauses>();
            fn.contracts->definitions.push_back(std::make_shared<ExpressionNode>());
            if (mode == 1) fn.body->type = std::make_unique<UnknownType>();
            if (mode >= 2) fn.returnType = basic("Void");
            if (mode == 2) fn.body->statements.push_back(id("x.z"));
            if (mode == 3) {
                auto call = std::make_unique<Fixed<MethodCallNode>>();
                call->methodName = "get";
                call->object = value(makeDictType(basic("Int").get(), owner().get()));
                call->type = owner();
                fn.body->statements.push_back(std::move(call));
            }
            c.visit(fn);
            require(bool(fn.returnType) == (mode != 1), "return inference");
        }
    }
    static void remaining() {
        auto& table = tessera::currentSession().codegen().symbolTable;
        for (int mode = 0; mode < 4; ++mode) {
            TypeChecker c;
            auto name = "bindCallback" + std::to_string(mode);
            auto callback = [](std::string result) {
                auto fn = std::make_unique<FunctionType>();
                fn->returnType = basic(result);
                return fn;
            };
            auto sig = callback("Int");
            if (mode >= 2) sig->parameterTypes.push_back(mode == 2 ? nullptr : callback("Int"));
            auto symbol = std::make_unique<FunctionSymbol>(name, mode ? T(std::move(sig)) : basic("Int"), nullptr, false, SymbolType::FUNCTION);
            require(table.addSymbol(name, std::move(symbol)), "overloaded function");
            std::vector<N> args;
            args.push_back(value(callback("Int")));
            std::vector<T> params;
            params.push_back(callback("Float"));
            c.checkFunctionArguments(args, params, name);
            require(c.hasErrors() == (mode != 3), "callback " + name);
        }
        {
            TypeChecker c;
            std::vector<N> args;
            args.push_back(value(std::make_unique<BoxType>(basic("Int"))));
            std::vector<T> params;
            params.push_back(std::make_unique<BoxType>(basic("Int")));
            setStrictOwnership(false);
            c.checkFunctionArguments(args, params, "take");
            setStrictOwnership(true);
            require(!c.hasErrors(), "implicit ownership transfer");
        }
        {
            TypeChecker c;
            ClassInstanceCreationNode stack;
            AccessFieldNode field;
            field.base = id("t");
            field.field = id("z");
            c.tensorLifetimeUses[field.base.get()] = &stack;
            c.checkTensorLifetimes(field);
            require(!c.hasErrors(), "tensor z component");
            c.declareOwnership("noType", nullptr);
            c.setShapeBinding("noType", nullptr, nullptr, true);
            ValueNode number("3", TokenType::INTEGER_LITERAL);
            c.changeShapeBinding("noType", &number, false);
            require(!c.findShapeBinding("noType")->integerValue, "untyped axis");
            stack.className = "Tensor";
            stack.templateArgs.push_back(basic("Real"));
            stack.templateArgs.push_back(std::make_unique<TensorAxisType>(TensorAxisType::Form::Symbol, ":_n"));
            c.checkTensorConstructor(stack);
            require(bool(c.provenTensor(&stack)), "symbolic constructor");
        }
        {
            TypeChecker c;
            BasicType result("Int");
            c.currentReturnType = &result;
            auto dict = std::make_unique<Fixed<DictLiteralNode>>();
            dict->type = basic("Int");
            VariableDeclarationNode field("innerField", basic("Int"), std::move(dict));
            field.hasExplicitType = true;
            field.isField = true;
            c.visit(field);
            require(field.type->isIntegerTy(), "nested field type");
        }
        {
            TypeChecker c;
            VariableDeclarationNode bad("failedFold", basic("Int"), value(basic("Int")));
            bad.isConstexpr = true;
            c.visit(bad);
            require(c.hasErrors() && !c.globalConstants.count(bad.name), "failed mandatory fold");
        }
        {
            TypeChecker c;
            Fixed<FunctionDeclarationNode> fn;
            fn.name = "pendingArg";
            fn.parameters.push_back(nullptr);
            auto sig = std::make_unique<FunctionType>();
            sig->returnType = std::make_unique<ClassType>("Unit");
            fn.returnType = sig->returnType->clone();
            fn.type = std::move(sig);
            fn.contracts = std::make_shared<ContractClauses>();
            c.visit(fn);
            require(c.ownershipScopes.empty(), "pending argument scope");
        }
        {
            TypeChecker c;
            auto op = std::make_unique<FunctionDeclarationNode>();
            op->name = "operator~";
            op->returnType = basic("Int");
            op->parameters.push_back(value(basic("BindLeft")));
            op->parameters.push_back(value(std::make_unique<ClassType>("RightOp")));
            c.operatorInstances.push_back(std::move(op));
            auto templ = std::make_unique<TemplateDeclarationNode>();
            templ->declaration = std::make_unique<FunctionDeclarationNode>();
            c.operatorTemplates.push_back(std::move(templ));
            bool ambiguous = false;
            BasicType left("BindLeft");
            require(!c.matchOperatorTemplate("operator~", left, &left, ambiguous), "cached parameter mismatch");
            BinaryExpressionNode expr;
            auto lhs = value(basic("BindLeft"));
            auto rhs = value(basic("BindRight"));
            c.resolveOperator(expr, "~", true, expr.globalOperator, lhs.get(), rhs.get());
            c.resolveOperator(expr, "~", true, expr.globalOperator, lhs.get(), nullptr);
            require(!expr.globalOperator, "unexpected operator selection");
            auto record = std::make_unique<ClassSymbol>("RightOp", nullptr, "");
            auto method = std::make_unique<FunctionType>();
            method->returnType = basic("String");
            record->methods["toString"] = std::make_unique<Symbol>("toString", std::move(method), nullptr, false, SymbolType::METHOD);
            require(table.addSymbol("RightOp", std::move(record)), "right operand");
            auto temporary = value(std::make_unique<ClassType>("RightOp"));
            c.resolveOperator(expr, "~", true, expr.globalOperator, lhs.get(), temporary.get());
            require(expr.globalOperator && expr.type->isIntegerTy(), "temporary right operand");
            Fixed<IdentifierNode> field("x.field");
            field.type = std::make_unique<ClassType>("RightOp");
            c.resolveOperator(expr, "~", true, expr.globalOperator, lhs.get(), &field);
            BinaryExpressionNode concat(std::move(temporary), "+", value(basic("String")));
            c.narrowFloatOperands(concat);
            require(dynamic_cast<MethodCallNode*>(concat.left.get()), "left toString conversion");
        }
        {
            TypeChecker c;
            for (int i = 0; i < 2; ++i) {
                auto templ = std::make_unique<TemplateDeclarationNode>();
                auto fn = std::make_unique<FunctionDeclarationNode>();
                fn->name = "operator~";
                auto p = std::make_unique<ParameterNode>();
                p->type = owner();
                fn->parameters.push_back(std::move(p));
                fn->returnType = basic("Int");
                templ->declaration = std::move(fn);
                c.operatorTemplates.push_back(std::move(templ));
            }
            bool ambiguous = false;
            require(!c.matchOperatorTemplate("operator~", *owner(), nullptr, ambiguous) && ambiguous, "ambiguous operator templates");
        }
        {
            TypeChecker c;
            ProgramNode program;
            for (std::string name : {"operatorInternal", "operator_internal", "operator%"}) {
                auto fn = std::make_unique<FunctionDeclarationNode>();
                fn->name = name;
                fn->returnType = basic("Int");
                for (std::string type : {"Nat", "String"}) {
                    auto p = std::make_unique<ParameterNode>();
                    p->name = "param" + type;
                    p->type = std::make_unique<ClassType>(type);
                    fn->parameters.push_back(std::move(p));
                }
                program.statements.push_back(std::move(fn));
            }
            c.visit(program);
            require(c.hasErrors(), "operator requires a user-defined operand");
        }
    }
    static void methodAndViewBindings() {
        {
            TypeChecker c;
            MethodCallNode map;
            map.methodName = "map";
            map.object = value(std::make_unique<ArrayType>(basic("Int"), 1));
            auto body = std::make_unique<Fixed<IfStatementNode>>();
            body->type = basic("Int");
            body->thenBlock = std::make_unique<BlockNode>();
            body->thenBlock->statements.push_back(std::make_unique<UnitNode>());
            auto* block = body->thenBlock.get();
            map.arguments.push_back(std::move(body));
            c.checkMethodCall(map);
            auto* parameter = dynamic_cast<IdentifierNode*>(block->statements.front().get());
            require(map.type && parameter && parameter->value == "$map_item" && !c.hasErrors(), "map placeholder in conditional block");
        }
        {
            TypeChecker c;
            add("nestedView", tensor({"3"}));
            c.declareOwnership("nestedView", tensor({"3"}));
            c.setShapeBinding("nestedView", tensor({"3"}).get(), nullptr, false);
            c.findOwnership("nestedView")->viewRank = 1;
            ArrayAccessNode access;
            access.array = id("nestedView.x");
            c.indexedUse = &access;
            access.array->accept(c);
            require(c.hasErrors() && !access.viewRank, "indexing a component through a tensor view");
        }
        {
            TypeChecker c;
            ClassInstanceCreationNode source;
            add("shadowedShape", tensor({"3"}));
            c.declareOwnership("shadowedShape", tensor({"3"}));
            c.setShapeBinding("shadowedShape", tensor({"3"}).get(), nullptr, false);
            c.findOwnership("shadowedShape")->tensorLifetime = &source;
            IdentifierNode direct("shadowedShape");
            c.visit(direct);
            require(c.tensorLifetimeUses.at(&direct) == &source && !c.unsafeTensorLifetimes.count(&source), "local tensor lifetime");
            c.shapeScopeStart = c.ownershipScopes.size();
            IdentifierNode captured("shadowedShape");
            c.visit(captured);
            require(c.tensorLifetimeUses.at(&captured) == &source && c.unsafeTensorLifetimes.count(&source), "captured tensor lifetime");
        }
    }
};
void testBindings() {
    struct Guard {
        std::ostringstream out;
        std::streambuf* old = std::cerr.rdbuf(out.rdbuf());
        bool strict = isStrictOwnership();
        Guard() {
            tessera::currentSession().codegen().symbolTable.enterScope();
            setStrictOwnership(true);
        }
        ~Guard() {
            std::cerr.rdbuf(old);
            tessera::currentSession().codegen().symbolTable.exitScope();
            setStrictOwnership(strict);
        }
    } guard;
    BindingTestAccess::ownership();
    BindingTestAccess::branchOwnership();
    BindingTestAccess::extraOwnedArgument();
    BindingTestAccess::expiredBindings();
    BindingTestAccess::undefinedNames();
    BindingTestAccess::loopOwnership();
    BindingTestAccess::scopedLookup();
    BindingTestAccess::lifetimes();
    BindingTestAccess::shapes();
    BindingTestAccess::operators();
    BindingTestAccess::enumBindings();
    BindingTestAccess::additional();
    BindingTestAccess::remaining();
    BindingTestAccess::methodAndViewBindings();
}
