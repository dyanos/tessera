#include "parser.h"
#include "compiler_session.h"
#include "lexer.h"
#include "all_ast.h"

struct ParserTestAccess {
    template<class F>
    static void check(const std::string& source, F run, bool invalid = false) {
        Lexer lexer(source);
        auto tokens = lexer.tokenize();
        Parser parser(tokens);
        parser.quietErrors = true;
        try {
            if (!run(parser)) throw std::logic_error("unexpected AST");
        } catch (const Parser::SyntaxError& e) {
            if (invalid) return;
            throw std::runtime_error(source + " " + e.what());
        } catch (const std::exception& e) {
            throw std::runtime_error(source + " " + e.what());
        }
        if (invalid) throw std::runtime_error("Expected syntax error for " + source);
    }

    static void run() {
        auto expression = [](Parser& p) { return bool(p.parseGeneratedExpression()); };
        auto statement = [](Parser& p) { return p.parseStatement() && p.isAtEnd(); };
        for (auto source : {"x match { case _ => var y = 1 }", "x match { case _ => if (true) {} }",
                            "id<(Int) => Int>(x)", "[x]", "xs[::,::]", "xs[1::,1::]",
                            "x >>| foo<Int>()", "x >>| y.method()", "map(x <- xs) { x }", "{}"})
            check(source, expression);
        for (auto source : {"map", "build { 1", "x is A.1", "x is -name"})
            check(source, expression, true);
        check("foo()\nis x", [](Parser& p) { return p.parseGeneratedExpression()->line == 2; });
        check("System.Console.Read()", [](Parser& p) {
            auto node = p.parseGeneratedExpression();
            auto* call = dynamic_cast<FunctionCallNode*>(node.get());
            return call && call->functionName == "readChar";
        });
        for (auto source : {"System.Console.Unknown()", "System.Custom.Read()"})
            check(source, [](Parser& p) {
                auto node = p.parseGeneratedExpression();
                return dynamic_cast<MethodCallNode*>(node.get()) != nullptr;
            });
        for (auto op : {"<-", "-=", ">>=", "&=", "|=", "^="})
            check(std::string("xs[0] ") + op + " y", [op](Parser& p) {
                auto node = p.parseGeneratedExpression();
                auto* assignment = dynamic_cast<AssignmentExpressionNode*>(node.get());
                return assignment && assignment->op == op;
            });
        check("_", [](Parser& p) {
            p.tokens.front().type = TokenType::OPERATOR;
            auto node = p.parseGeneratedExpression();
            return dynamic_cast<UnitNode*>(node.get()) != nullptr;
        });
        for (auto source : {"x:y}", "x+y}"})
            check(source, [](Parser& p) { return !p.looksLikeSetLiteral(); });
        check("1,", [](Parser& p) { return bool(p.parseSetLiteral()); }, true);
        check("x", [](Parser& p) {
            p.tokens.pop_back();
            return p.peek(1).type == TokenType::END_OF_FILE && !p.looksLikeDictLiteral() && !p.looksLikeSetLiteral();
        });
        for (auto source : {"[@", "[@Derive"})
            check(source, [](Parser& p) {
                p.tokens.pop_back();
                return !p.atMacroAttribute();
            });
        check("[x", [](Parser& p) {
            p.tokens.pop_back();
            return bool(p.parseSimpleExpression());
        }, true);
        for (auto source : {"return {}", "return", "constexpr(1)", "constexpr var x = 1", "molecule { atom; }"})
            check(source, statement);
        for (auto source : {"if (true) {} else 1", "for (1) {}", "for (x <- xs.1) {}",
                            "pmap(x y)", "unsafe access(x) {}", "val $1$ = 1"})
            check(source, statement, true);
        for (auto source : {"x,y,", "x,y;"})
            check(source, [](Parser& p) { return p.parseStatement() && p.check(TokenType::OPERATOR, ","); });
        for (auto width : {"1x", "-1"})
            check("molecule { lattice 1 x 2 }", [width](Parser& p) {
                p.tokens.at(3).value = width;
                return bool(p.parseStatement());
            }, true);
        check("requires /* gap */ f()[0][x]", [](Parser& p) {
            BlockNode node;
            p.parseContractClauseList(node, true);
            return node.contracts && node.contracts->requiresClauses.at(0).text == "f()[0][x]";
        });
        check("requires x", [](Parser& p) {
            p.tokens.pop_back();
            BlockNode node;
            p.parseContractClauseList(node, true);
            return node.contracts && node.contracts->requiresClauses.at(0).text == "x";
        });
        check("[% lemma", [](Parser& p) {
            p.tokens.pop_back();
            std::vector<std::unique_ptr<ASTNode>> nodes;
            p.parseSpecificationDeclarations(nodes);
            return nodes.empty();
        }, true);
        check("[% lemma filter() {} %]", [](Parser& p) {
            std::vector<std::unique_ptr<ASTNode>> nodes;
            p.parseSpecificationDeclarations(nodes);
            return dynamic_cast<FunctionDeclarationNode&>(*nodes.at(0)).isLemma;
        });
        check("macro disappear { () => { ; }; } def demo() { disappear!(); }", [](Parser& p) {
            return bool(p.parse());
        });
        check("disappear!();", [](Parser& p) { return !p.parseStatement() && p.isAtEnd(); });
        check("[% disappear!();", statement, true);
        check("base.name = alias", [](Parser& p) { return p.parseImportStatement() && p.isAtEnd(); });
        for (auto source : {".", "foo ="})
            check(source, [](Parser& p) { return bool(p.parseImportStatement()); }, true);
        for (auto source : {"extends", "(x", "{ x.class Y }"})
            check(source, [](Parser& p) {
                p.classScopes.push_back("Outer");
                p.collectNestedTypeNames();
                return p.nestedTypeNames.empty();
            });
        check("demo(): Unit = 1", [](Parser& p) {
            p.templateTypeParams.push_back("Unit");
            return p.parseFunctionDeclaration() && p.isAtEnd();
        });
        const bool saved = tessera::currentSession().deferredLambda;
        tessera::currentSession().deferredLambda = true;
        check("val f: (Int) => Int", statement);
        tessera::currentSession().deferredLambda = saved;
    }
};

void testExpressions() {
    ParserTestAccess::run();
}
