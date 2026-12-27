#include "parser.h"
#include "all_ast.h"
#include "lexer.h"
#include "macro_expander.h"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <type_traits>

void requireTest(bool ok) {
    if (!ok) throw std::runtime_error("assertion failed");
}

template<class T>
T& asNode(ASTNode& node) { return dynamic_cast<T&>(node); }

template<class T, class = void>
struct HasMetadata : std::false_type {};

template<class T>
struct HasMetadata<T, std::void_t<decltype(std::declval<T>().metadata)>> : std::true_type {};

template<class T>
void checkFunction(T& fn, int id) {
    if constexpr (!HasMetadata<T>::value) throw std::runtime_error("missing metadata");
    else {
        if (fn.name == "plain") {
            requireTest(!fn.metadata && !fn.contracts);
            return;
        }
        auto& m = fn.metadata.value();
        if (id == 1) requireTest(m.effects.value().names.empty());
        if (id == 2 || id == 7) {
            requireTest(m.effects.value().names.empty() && m.cost.value().text == "1" &&
                        m.memory.value().text == "1" && m.parallelizable);
            requireTest(fn.contracts && fn.contracts->requiresClauses.at(0).text == "n >= 0" &&
                        fn.contracts->ensuresClauses.at(0).text == "result == n");
        }
        if (id == 3) {
            auto& c = m.cost.value();
            auto& r = m.memory.value();
            auto& e = m.effects.value();
            auto& p = m.parallelizable.value();
            std::string line = "cost O(n * m) memory O(n) effects { IO, Random } parallelizable";
            requireTest(c.text == "n * m" && r.text == "n" && e.names == std::vector<std::string>{"IO","Random"});
            requireTest(c.start.line == 2 && c.start.column == 1 && c.first.line == 2 && c.first.column == 8 &&
                        c.end.line == 2 && c.end.column == 13 && r.start.line == 2 && r.start.column == line.find("memory")+1 &&
                        r.first.column == line.find("O(n)", 10)+3 && r.end.column == r.first.column+1 &&
                        e.start.line == 2 && e.start.column == line.find("effects")+1 &&
                        p.line == 2 && p.column == line.find("parallelizable")+1);
        }
        if (id == 4) requireTest(fn.contracts && fn.contracts->requiresClauses.at(0).text == "cost > 0" &&
                                 m.cost.value().text == "cost");
    }
}

void checkRecovery() {
    for (std::string bad : {"effects {} effects {}", "cost O(n) cost O(1)", "memory O(n) memory O(1)",
                            "parallelizable parallelizable", "cost O(n", "memory O(n", "effects { IO"}) {
        auto word = bad.substr(0, bad.find(' '));
        auto tokens = Lexer("macro probe { () => { 777 }; }\ndef bad(): Int\n" + bad +
                            "\ndef good(): Int { return probe!(); }").tokenize();
        macros::registry().resetUserMacros();
        std::ostringstream log;
        auto old = std::cerr.rdbuf(log.rdbuf());
        try { Parser(tokens).parse(true); } catch (const std::runtime_error&) {}
        std::cerr.rdbuf(old);
        requireTest(log.str().find(word) != std::string::npos &&
                    log.str().find("at line 3, column " + std::to_string(bad.rfind(word)+1)) != std::string::npos);
        requireTest(std::any_of(tokens.begin(), tokens.end(), [](auto& t){ return t.value == "777" && t.expansion; }));
    }
}

void runCase(int id) {
    if (id == 5) return checkRecovery();
    std::string input = "def keep(n: Int): Int\n";
    if (id == 1) input += "effects {}";
    if (id == 2 || id == 7) input += "requires n >= 0 ensures result == n effects {} cost O(1) memory O(1) parallelizable";
    if (id == 3) input += "cost O(n * m) memory O(n) effects { IO, Random } parallelizable";
    input += " { return n; }\ndef plain(n: Int): Int { return n; }";
    if (id == 4) {
        input = "macro pick { ($x:ident) => { obj.$x }; }\n";
        for (std::string w : {"requires","ensures","cost","effects","memory","parallelizable"})
            input += "def pick" + w + "(cost: Int): Int requires cost > 0 cost O(cost) { return pick!(" + w + "); }\n";
    }
    auto tokens = Lexer(input).tokenize();
    macros::registry().resetUserMacros();
    auto tree = Parser(tokens).parse();
    if (id == 7) tree = tree->clone();
    auto& statements = asNode<ProgramNode>(*tree).statements;
    requireTest(statements.size() == (id == 4 ? 6 : 2));
    for (auto& stmt : statements) {
        auto& fn = asNode<FunctionDeclarationNode>(*stmt);
        if (id == 4) {
            auto& ret = asNode<ReturnStatementNode>(*fn.body->statements.at(0));
            auto& field = asNode<AccessFieldNode>(*ret.expression);
            requireTest(asNode<IdentifierNode>(*field.field).value == fn.name.substr(4));
        }
        checkFunction(fn, id);
    }
}

int main() {
    int failures = 0;
    for (int id : {1,2,3,4,5,7}) {
        try { runCase(id); std::cout << "A" << id << " PASS\n"; }
        catch (const std::exception& e) { ++failures; std::cout << "A" << id << " FAIL " << e.what() << "\n"; }
    }
    return failures;
}
