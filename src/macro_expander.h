#pragma once

#include "token.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace macros {

constexpr char kMarkSeparator = '\x01';

enum class FragmentKind { Ident, Expr, Ty, Pat, Stmt, Block, Item, Literal, TT };

struct Node {
    enum class Kind { Tok, Var, Rep, Group };
    Kind kind = Kind::Tok;
    Token tok{};
    std::string name;
    FragmentKind fragment = FragmentKind::TT;
    std::vector<Node> children;
    std::string open;
    std::string close;
    bool hasSeparator = false;
    Token separator{};
    std::string op;
};

struct Rule {
    std::vector<Node> pattern;
    std::vector<Node> body;
    int line = 0;
    int column = 0;
};

enum class ProcKind { None, FunctionLike, Attribute, Derive };

struct TypedDefinition;

struct MacroDef {
    std::string name;
    std::vector<Rule> rules;
    int line = 0;
    int column = 0;
    ProcKind proc = ProcKind::None;
    std::string procSymbol;
    std::shared_ptr<const TypedDefinition> typed;
};

struct Expansion {
    std::string name;
    int line = 0;
    int column = 0;
    int parent = 0;
    int depth = 0;
};

class MacroError : public std::runtime_error {
public:
    MacroError(const std::string& message, int line, int column)
        : std::runtime_error(message), line(line), column(column) {}
    int line;
    int column;
};

struct StructField {
    std::string name, type;
    bool isMutable, hasDefault;
    std::string typeName;
    std::vector<std::string> typeArgs;
};

struct StructFields {
    std::string name, parent;
    std::vector<StructField> entries;
    int32_t constructorCount = 0;
};

using ProcInvoker = std::function<std::vector<Token>(const MacroDef&, const std::vector<Token>& args,
                                                     const std::vector<Token>& item, uint32_t mark, const StructFields*)>;

class Registry {
public:
    std::map<std::string, MacroDef> macros;
    std::vector<Expansion> expansions{Expansion{}};
    uint32_t nextMark = 1;
    static constexpr int defaultDepth = 128;
    int depthLimit = defaultDepth;
    std::string mainFile;
    ProcInvoker procInvoker;
    std::string callSiteMarks;

    const MacroDef* find(const std::string& name) const;
    void add(MacroDef def);
    void resetUserMacros();
};

Registry& registry();

std::string baseName(const std::string& value);
bool hasMarks(const std::string& value);
std::string marksOf(const std::string& value);
std::string withMark(const std::string& value, uint32_t mark);
std::string withMarks(const std::string& base, const std::string& marks);

bool isOpenDelimiter(const Token& token);
std::string closingFor(const std::string& open);
size_t matchingClose(const std::vector<Token>& tokens, size_t open);

void collectDefinitions(std::vector<Token>& tokens);

using FragmentParser = std::function<size_t(FragmentKind, std::vector<Token>&)>;

std::vector<Token> expand(const MacroDef& def, const std::vector<Token>& input, const Token& callSite,
                          int callExpansion, const FragmentParser& parseFragment);

std::vector<Token> expandProc(const MacroDef& def, const std::vector<Token>& args, const std::vector<Token>& item,
                              const Token& callSite, int callExpansion, const StructFields* fields = nullptr);

std::string expansionNote(int expansion);

std::string tokensToText(const std::vector<Token>& tokens);

std::string formatExpanded(const std::vector<Token>& tokens);

}
