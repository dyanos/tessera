#include "LatexMathEqParser.h"
#include "all_ast.h"
#include "macro_proc.h"
#include "macro_proc_internal.h"
#include <stdexcept>

namespace {

using namespace macros;
using namespace macros::detail;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error("math/proc regression: " + message);
}

template<class F>
void reject(F action, const std::string& expected) {
    try {
        action();
    } catch (const std::runtime_error& e) {
        require(std::string(e.what()).find(expected) != std::string::npos, e.what());
        return;
    }
    require(false, "expected " + expected);
}

void mathTokens() {
    using T = TokenType;
    const Token slash{T::OPERATOR, "\\", 1, 1};
    const Token one{T::INTEGER_LITERAL, "1", 1, 1};
    std::vector<Token> tokens{one};
    size_t position = 0;
    LatexMathEqParser parser(&tokens, &position);
    require(parser.peek(3).value == "1", "lookahead at end");
    require(parser.parse()->nodeType == ASTNodeType::VALUE, "bare expression");
    require(parser.advance().value == "1" && position == 1, "advance after end");
    require(parser.tryPeekLatexCommand().empty(), "end of command");
    tokens = {{T::COMMENT, "//", 1, 1}};
    position = 0;
    require(!parser.match(T::OPERATOR) && position == 1, "trailing comment");
    tokens = {one, slash};
    position = 0;
    reject([&]{ parser.parseMatrixEnvironment("matrix"); }, "in matrix environment");
    tokens = {slash, {T::IDENTIFIER, "left", 1, 2}, {T::OPERATOR, "+", 1, 6}};
    position = 0;
    reject([&]{ parser.parse(); }, "Expected a delimiter");
    tokens = {slash, {T::IDENTIFIER, "", 1, 2}};
    position = 0;
    require(parser.parse()->nodeType == ASTNodeType::IDENTIFIER, "empty command identifier");
    for (auto number : {"abc", "12x"}) {
        tokens = {{T::INTEGER_LITERAL, number, 1, 1}};
        position = 0;
        reject([&]{ parser.parse(); }, "Invalid integer literal");
    }
    tokens = {{T::IDENTIFIER, "x", 1, 1}, {T::OPERATOR, "_", 1, 2}};
    position = 0;
    reject([&]{ parser.parse(); }, "simple subscript");
}

int64_t invalidStreams(int64_t args, int64_t) {
    require(tess_ts_len(args) == 1, "comment in arguments");
    require(!tess_ts_len(0) && tess_ts_kind(0, 0) == -1, "invalid handle");
    tess_ts_push(0, 0, nullptr);
    tess_ts_push_call_site(0, nullptr);
    tess_ts_push_from(0, args, 0);
    tess_ts_append(0, args);
    tess_ts_append(args, 0);
    tess_ts_append(args, args);
    require(tess_ts_len(args) == 1, "invalid append");
    tess_ts_push(args, 0, nullptr);
    tess_ts_push_call_site(args, nullptr);
    require(!*tess_ts_text(args, 1) && !*tess_ts_text(args, 2), "null text");
    require(!tess_ts_len(tess_ts_slice(0, 0, 1)), "missing slice");
    require(!tess_ts_len(tess_ts_parse(nullptr)), "null source");
    require(!tess_ts_len(tess_ts_parse("// comment")), "comment source");
    require(!tess_ts_split_count(0, ",") && !tess_ts_len(tess_ts_split_part(0, ",", 0)), "missing split");
    require(!*tess_ts_to_string(0), "missing text");
    return 0;
}

int64_t invalidFields(int64_t, int64_t item) {
    require(!tess_ts_field_property(item, -1, 0), "negative field");
    require(!*tess_ts_field(item, 1, 0), "missing field");
    require(!*tess_ts_field_type_arg(0, 0, 0), "missing struct");
    require(!*tess_ts_field_type_arg(item, 0, -1), "negative argument");
    require(!*tess_ts_field_type_arg(item, 0, 0), "missing argument");
    return item;
}

void procCalls() {
    MacroDef def;
    def.name = "probe";
    def.procSymbol = "coverage#probe";
    StructFields fields;
    fields.entries.emplace_back();
    auto call = [&] {
        return invokeProc(def, {{TokenType::COMMENT, "//", 2, 1}, {TokenType::IDENTIFIER, "x", 3, 1}},
                          {{TokenType::IDENTIFIER, "Point", 4, 7}}, 1, &fields);
    };
    reject(call, "no entry point");
    auto& entry = procEntries()[def.procSymbol];
    reject(call, "no entry point");
    entry = reinterpret_cast<uint64_t>(&invalidStreams);
    require(call().empty(), "invalid result");
    entry = reinterpret_cast<uint64_t>(&invalidFields);
    reject(call, "struct field index out of bounds");
    entry = reinterpret_cast<uint64_t>(+[](int64_t, int64_t) -> int64_t {
        tess_ts_error(nullptr, 0, 0);
        return 0;
    });
    try {
        call();
        require(false, "missing diagnostic");
    } catch (const MacroError& e) {
        require(!e.line && !e.column && std::string(e.what()) == "procedural macro failed", "stale location");
    }
    procEntries().erase(def.procSymbol);
}

void procAttributes() {
    std::string error;
    require(procWrapperSource(nullptr, error).empty(), "null program");
    ProgramNode root;
    auto attr = std::make_unique<AttributeNode>();
    auto& node = *attr;
    root.statements.push_back(std::move(attr));
    auto fails = [&](std::string expected) {
        error.clear();
        require(procWrapperSource(&root, error).empty(), "unexpected wrapper");
        require(error.find(expected) != std::string::npos, error);
    };
    fails("declares no");
    node.target = std::make_unique<FunctionDeclarationNode>();
    node.expr = std::make_unique<ValueNode>();
    fails("declares no");
    node.expr = std::make_unique<IdentifierNode>("Other");
    fails("declares no");
    node.expr = std::make_unique<IdentifierNode>("Macro");
    fails("must take 1");
    auto call = std::make_unique<FunctionCallNode>();
    auto& fn = *call;
    node.expr = std::move(call);
    fails("declares no");
    fn.functionName = "DeriveMacro";
    fails("needs one string");
    fn.arguments.push_back(std::make_unique<ValueNode>("1", TokenType::INTEGER_LITERAL));
    fails("needs one string");
}

void procModules() {
    std::string error;
    require(!readProcList(nullptr, "bad", error) && error.find("no macro list") != std::string::npos, "missing list symbol");
    auto fails = [&](std::string fixture, std::string expected) {
        error.clear();
        auto runtime = [](const std::string&) -> void* { return nullptr; };
        require(!loadProcModule("tests/coverage/proc_" + fixture + ".ll", runtime, error), fixture);
        require(error.find(expected) != std::string::npos, fixture + " " + error);
    };
    fails("absent", "cannot read");
    fails("empty", "defines no macros");
    fails("arch", "cannot create the macro JIT");
    fails("null", "no macro list");
    fails("missing", "has no entry for 'missing'");
}

}

void testMathProc() {
    mathTokens();
    procAttributes();
    procCalls();
    procModules();
}
