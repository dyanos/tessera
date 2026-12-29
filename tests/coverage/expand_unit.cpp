#include "lexer.h"
#include "macro_expander.h"
#include "macro_typed.h"
#include "parser.h"
#include "macro_parser_detail.h"
#include "ClassDeclarationNode.h"
#include "codegen.h"

namespace {
using namespace macros;
using Tokens = std::vector<Token>;

void check(bool value, const std::string& label) {
    if (!value) throw std::runtime_error("macro test failed: " + label);
}

Tokens lex(const std::string& source) {
    auto tokens = Lexer(source).tokenize();
    tokens.pop_back();
    return tokens;
}

template<class Fn>
void rejects(Fn fn, const std::string& expected) {
    try {
        fn();
    } catch (const std::runtime_error& error) {
        check(std::string(error.what()).find(expected) != std::string::npos, error.what());
        return;
    }
    throw std::runtime_error("missing error: " + expected);
}

void declarations() {
    check(!findTyped("absent"), "unknown typed macro");
    check(!registerTypedModule("typed value; (typed)"), "non-module");
    check(!registerTypedModule("typed(); typed macro mixed() { 1 }"), "mixed module");
    check(registerTypedModule("/*header*/ typed macro /*name*/ single() { /*body*/ 1 }"), "module");
    check(findTyped("single")->body.size() == 1, "typed comments");
    auto invalid = [](Tokens tokens, const std::string& expected) {
        rejects([&] { collectDefinitions(tokens); }, expected);
    };
    invalid(lex("typed macro"), "expected identifier");
    invalid(lex("typed macro foo"), "expected '('");
    auto unknown = lex("typed macro foo() { x }");
    unknown.at(6).type = TokenType::UNKNOWN;
    invalid(unknown, "invalid token");
    invalid(lex("macro foo {"), "unclosed");
    invalid(lex("macro foo { ($() []*) => {} }"), "after a repetition");
    invalid(lex("macro foo { ($() one two) => {} }"), "after a repetition");
    invalid(lex("macro foo { ($x = y) => {} }"), "expected '$x:kind'");
    invalid(lex("macro foo { ($x:if) => {} }"), "unknown fragment kind");
    for (auto kind : {"expr", "stmt", "ty"}) {
        invalid(lex(std::string("macro foo { ($x:") + kind + " name) => {} }"), "may not be followed");
    }
    auto inPattern = lex("macro condition { ($x:pat in) => {} }");
    inPattern.at(8).type = TokenType::KEYWORD;
    collectDefinitions(inPattern);
    auto fragment = lex("macro macro 1 2 macro");
    collectDefinitions(fragment);
    check(fragment.size() == 5, "incomplete declarations");
    auto defs = lex(R"(
        macro follows {
            /*rule*/ (/*pattern*/ $x:ty => $y:pat ; $z:ty if) => { $ };
            ($x:ident $()*) => {};
            ($($()* $x:ident)*) => {};
            ($([] $x:ident)*) => {};
        }
        macro readTree { ($x:tt) => { $x } }
        macro readExpr { ($x:expr) => { $x } }
        macro group { ([]) => {} }
        macro optionalValue { ($($x:ident)? ;) => { $($x)? } }
        macro emptyRepeat { ($()* ;) => { 1 } }
        macro repeat { ($x:ident ; $($y:ident),*) => { $($x $y)* } }
        macro repeated { ($(a b),* c) => {} }
        macro passthrough { () => { ident_concat + ident_concat ! [] } }
    )");
    collectDefinitions(defs);
    check(defs.empty(), "collected declarations");
}

void expansion() {
    Token site{TokenType::IDENTIFIER, "call", 7, 9};
    auto invoke = [&](std::string name, Tokens tokens, FragmentParser parse = {}) {
        auto def = registry().find(name);
        check(def != nullptr, name);
        return expand(*def, tokens, site, 0, parse);
    };
    Tokens booleans{{TokenType::KEYWORD, "true", 1, 1}, {TokenType::OPERATOR, ",", 1, 2},
                    {TokenType::KEYWORD, "false", 1, 3}};
    check(invoke("concat", booleans).at(0).value == "truefalse", "keyword literals");
    rejects([&] { invoke("group", lex("x")); }, "expected '['");
    rejects([&] { invoke("readTree", lex(")")); }, "unexpected ')'");
    rejects([&] { invoke("repeated", lex("a b , a x")); }, "expected 'b'");
    for (size_t size : {0, 2, 3}) {
        rejects([&] {
            invoke("readExpr", lex("a"), [size](FragmentKind, Tokens& input) {
                if (size == 3) input.clear();
                return size;
            });
        }, "expected a expression");
    }
    check(invoke("optionalValue", lex("yes ;")).at(0).value == "yes", "optional");
    check(invoke("emptyRepeat", lex(";")).at(0).value == "1", "empty repetition");
    check(tokensToText(invoke("repeat", lex("x ; a,b"))) == "x a x b", "outer binding");
    check(invoke("passthrough", {}).size() == 6, "non-call identifier");
    MacroDef missing;
    missing.name = "missing";
    rejects([&] { expand(missing, {}, site, 0, {}); }, "no rule");
    auto malformed = *registry().find("readTree");
    malformed.rules.front().pattern.front().fragment = static_cast<FragmentKind>(-1);
    rejects([&] { expand(malformed, {}, site, 0, {}); }, "valid macro fragment");
    malformed.rules.front().pattern.front().kind = static_cast<Node::Kind>(-1);
    rejects([&] { expand(malformed, {}, site, 0, {}); }, "invalid macro pattern node");
    malformed = *registry().find("readTree");
    malformed.rules.front().body.front().kind = static_cast<Node::Kind>(-1);
    rejects([&] { expand(malformed, lex("x"), site, 0, {}); }, "invalid macro body node");
    auto unbound = *registry().find("readTree");
    unbound.rules.front().body.front().name = "missing";
    rejects([&] { expand(unbound, lex("a"), site, 0, {}); }, "still repeating");
    auto repeat = *registry().find("repeat");
    repeat.rules.front().body.front().children.back().name = "missing";
    rejects([&] { expand(repeat, lex("a ; b"), site, 0, {}); }, "no repeating");
    rejects([&] { invoke("ident_concat", lex("(a,b),")); }, "takes identifiers");
    check(formatExpanded(invoke("quote", {})) == "tokens()\n", "empty quote");
    check(formatExpanded(invoke("quote", lex("#arg"))) == "tokens().append(arg)\n", "splice");
    check(invoke("quote", lex("# 1 #")).at(2).value == "# 1 #", "literal hash");
    check(invoke("stringify", lex("a /*ignored*/ b")).at(0).value == "a b", "stringify");
    check(tokensToText(lex("a /*ignored*/ b")) == "a b", "render comments");
    check(marksOf(withMark(withMark("a", 3), 5)) == "3.5", "nested marks");
    check(expansionNote(99999999).empty(), "unknown expansion");
    auto rendered = formatExpanded(Lexer("/*doc*/ a!(x,y)[0][1].b: f_('a'())() + (1) + !x;").tokenize());
    check(rendered == "a!(x, y)[0][1].b: f_('a'())() + (1) + ! x;\n", rendered);
    rejects([&] { expandProc(missing, {}, {}, site, 0); }, "no macro host");
    registry().procInvoker = [](auto&&...) -> Tokens { throw MacroError("host failed", 0, 0); };
    try {
        expandProc(missing, {}, {}, site, 0);
        check(false, "host failure");
    } catch (const MacroError& error) {
        check(error.line == 7 && error.column == 9, "host error location");
    }
}

void parseCalls() {
    auto parse = [](const std::string& source) {
        auto tokens = Lexer(source).tokenize();
        Parser parser(tokens);
        parser.quietErrors = true;
        parser.parse();
    };
    auto input = lex("x");
    Parser parser(input);
    parser.quietErrors = true;
    rejects([&] { parser.parseFragment(static_cast<int>(FragmentKind::TT)); }, "unsupported fragment kind");
    rejects([&] { parse("macro bad {}"); }, "has no rules");
    for (auto kind : {ProcKind::Attribute, ProcKind::Derive, ProcKind::FunctionLike}) {
        MacroDef proc;
        proc.name = kind == ProcKind::Attribute ? "Inspect" : kind == ProcKind::Derive ? "Describe" : "Emit";
        proc.proc = kind;
        registry().add(proc);
    }
    int invocations = 0;
    registry().procInvoker = [&invocations](const MacroDef& def, const Tokens&, const Tokens& item, uint32_t, const StructFields*) {
        ++invocations;
        if (def.name == "Inspect") return item;
        if (def.name == "Emit") return lex("line!() + 1");
        return lex("members { val extra: Int = 1; }");
    };
    for (auto source : {"unknown!();", "Describe!();", "Emit!x;", "Emit!+;", "[@Derive] struct A {}",
                        "[@Derive(Unknown, Inspect)] struct A {}", "[@Emit] struct A {}"}) {
        try { parse(source); } catch (const std::runtime_error&) {}
    }
    check(invocations == 0, "wrong macro form");
    parse("macro noop { () => {} } noop!();");
    auto item = [](const std::string& source) {
        auto tokens = lex(source);
        Parser p(tokens);
        p.quietErrors = true;
        return p.parseFragment(static_cast<int>(FragmentKind::Item));
    };
    check(item("Emit!() /*tail*/") == 0, "top-level replacement");
    check(item("[@Derive(/*name*/ Describe)] struct Box {}") == 0, "derive replacement");
    rejects([&] { item("[@Inspect"); }, "expected ']'");
    rejects([&] { item("[@Inspect()"); }, "expected ']'");
    parse("[@Inspect] struct Foo {}");
    parse("[@Derive(/*test*/ Describe)] struct Bar {}");
    parse("def fun(): Int { return Emit!(); }");
    rejects([&] { parse("[@Derive(Describe ; Describe)] struct Foo {}"); }, "expected ','");
    rejects([&] { parse("[@Derive(Describe, Inspect)] struct Foo {}"); }, "unknown derive macro");
    rejects([&] { parse("[@Inspect() struct Foo {}"); }, "expected ']'");
    for (auto source : {"other()", "members()"}) {
        registry().procInvoker = [source](auto&&...) { return lex(source); };
        check(item("[@Derive(Describe)] struct Box {}") == 0, "non-member result");
    }
    registry().procInvoker = [](auto&&...) { return lex("line ! +"); };
    auto invalid = Lexer("Emit!()").tokenize();
    Parser nested(invalid);
    rejects([&] { nested.parseGeneratedExpression(); }, "Expected ')', but found '!'");
    registry().procInvoker = {};
}

void reflection() {
    StructFields fields;
    ClassDeclarationNode box;
    box.isStruct = true;
    box.name = "ReflectionBox";
    box.isExternal = true;
    check(!macros::detail::describeStruct(&box, fields), "external struct");
    box.isExternal = false;
    box.constructorParams.push_back(nullptr);
    box.constructorParams.push_back(std::make_unique<ParameterNode>("data", Type::makeArray(Type::makeBasic("Int"), 4)));
    check(macros::detail::describeStruct(&box, fields), "struct without body");
    check(fields.constructorCount == 1 && fields.entries.at(0).typeName == "Array" &&
          fields.entries.at(0).typeArgs.at(0) == "Int", "array element");
    auto body = std::make_unique<ClassBodyNode>();
    body->fields.push_back(nullptr);
    box.body = std::move(body);

    auto& symbols = tessera::currentSession().codegen().symbolTable;
    symbols.enterScope();
    auto generic = std::make_unique<TemplateSymbol>();
    generic->typeParameters.push_back("T");
    generic->declaration = std::make_unique<ClassDeclarationNode>();
    const std::string name = "ReflectionContainer";
    symbols.addSymbol(name, std::move(generic));
    std::vector<std::unique_ptr<Type>> args;
    args.push_back(Type::makeBasic("Int"));
    auto instance = templateInstanceName(name, args);
    symbols.addSymbol(instance, std::make_unique<ClassSymbol>(instance, nullptr, ""));
    check(instantiateTemplateClass(name, args) != nullptr, "instance registration");
    box.constructorParams.push_back(std::make_unique<ParameterNode>("value", std::make_unique<ClassType>(instance)));
    check(macros::detail::describeStruct(&box, fields), "reflect template");
    check(fields.entries.at(1).typeName == name && fields.entries.at(1).typeArgs.at(0) == "Int", "template argument");
    symbols.exitScope();

    Token site{TokenType::IDENTIFIER, "derive", 2, 4};
    auto declaration = lex("struct A {}; /*end*/");
    macros::detail::insertMembers(declaration, lex("x"), site);
    check(declaration.at(3).value == "x" && declaration.at(4).value == "}", "insert before closing brace");
    for (auto source : {"; /*end*/", "struct A", "struct A()"}) {
        auto truncated = lex(source);
        rejects([&] { macros::detail::insertMembers(truncated, lex("x"), site); }, "require a declaration body");
    }
}

}

void testExpansion() {
    auto saved = macros::registry();
    macros::registry().resetUserMacros();
    macros::registry().procInvoker = {};
    declarations();
    expansion();
    parseCalls();
    reflection();
    macros::registry().resetUserMacros();
    check(!macros::registry().find("readTree") && macros::registry().find("quote"), "registry reset");
    macros::registry() = std::move(saved);
}
