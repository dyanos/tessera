#include "parser.h"
#include "lexer.h"
#include "all_ast.h"
#include "absolute_memory.h"
#include "macro_expander.h"

namespace {
void parseTokens(std::vector<Token> tokens, const std::string& expected = {}, bool fragment = false, bool recover = false) {
    Parser parser(tokens);
    parser.quietErrors = true;
    parser.fragmentMode = fragment;
    try {
        parser.parse(recover);
    } catch (const std::runtime_error& e) {
        if (!expected.empty() && std::string(e.what()).find(expected) != std::string::npos) return;
        throw std::runtime_error("expected " + expected + ", got " + e.what());
    }
    if (!expected.empty()) throw std::runtime_error("expected " + expected);
}

void parse(const std::string& source, const std::string& expected = {}, bool fragment = false, bool recover = false) {
    try {
        parseTokens(Lexer(source).tokenize(), expected, fragment, recover);
    } catch (const std::runtime_error& e) {
        throw std::runtime_error(source + ": " + e.what());
    }
}
}

void testParser() {
    parse("precedencegroup; prefix; interface; constexpr(1);");
    parse("infix def f() {}");
    parse("infix operator missing", "Expected operator symbol");
    auto emptySymbol = Lexer("prefix operator +;").tokenize();
    emptySymbol.at(2).value.clear();
    parseTokens(emptySymbol, "Expected operator symbol");
    auto partial = Lexer("prefix operator +;;").tokenize();
    partial.pop_back();
    parseTokens(partial);
    for (std::string op : {"+", "!", "~", "*"})
        parse("def operator " + op + "(a: Amount): Int = 1");
    parse("}", "Parser Error");
    parse("def operator }", "1 syntax error", false, true);
    parse("val = var x = 1; val = struct Valid {}", "2 syntax error", false, true);
    parse("enum E { A override def f(): Int = 1;; }");
    parse("template<1>", "template parameter list");
    parse("interface A B");
    parse("interface A =", "Parser Error");
    parse("constexpr \"var\" x = 1", "Expected def, val or var");
    parse("async f()");
    parse("async return", "Parser Error");
    parse("class C { 1 }", "Unexpected token in class body");
    parse("[@Marker] class C {}");
    parse("[@Intrinsic()] external def sample(): Int");
    parse("import other.module;");
    parse("import std.memory;", "direct standard library import");
    auto expanded = Lexer("import std.memory;").tokenize();
    expanded.at(0).expansion = 1;
    parseTokens(expanded, "direct standard library import");
    const std::string region = "unsafe region port = std.memory.ram(0, 4, ui32, ";
    const std::string direct = "require a direct declaration";
    parse(region + "ro);", direct);
    tessmem::compilation().enabled = true;
    parse(region + "ro);", direct, true);
    for (int i : {0, 1}) {
        auto tokens = Lexer(region + "ro);").tokenize();
        tokens.at(i).expansion = 1;
        parseTokens(tokens, direct);
    }
    parse(region + "wo);");
    parse(region + "rw);");
    parse(region + "none);", "expected ro, wo or rw");
    tessmem::compilation() = {};
    auto& registry = macros::registry();
    registry.macros["unitMacro"].name = "unitMacro";
    parse("unitMacro!(); class C { unitMacro!(); }", {}, true);
    registry.macros.at("unitMacro").proc = macros::ProcKind::Attribute;
    parse("[@unitMacro] class C {}", "macro attribute inside a macro fragment", true);
    registry.macros.erase("unitMacro");
}
