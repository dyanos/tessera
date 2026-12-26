#include "repl_input.h"
#include "lexer.h"

#include <istream>
#include <ostream>
#include <unordered_set>

namespace {

struct Cell {
    bool incomplete = false;
    bool statement = false;
    bool trailingComment = false;
    std::string lastOperator;
    bool empty = true;
};

Cell inspect(const std::string& text) {
    static const std::unordered_set<std::string> statements = {
        "val", "var", "def", "struct", "class", "enum", "object", "interface",
        "import", "public", "private", "external", "constexpr", "template", "async",
        "operator", "precedencegroup", "infix", "prefix", "postfix", "macro",
        "if", "while", "for", "return", "break", "continue", "unsafe", "unatomic",
        "molecule", "cfd", "ode", "protein", "assert", "print", "println"
    };
    static const std::unordered_set<std::string> assignments = {
        "=", "+=", "-=", "*=", "/=", "%=", "**=", "<<=", ">>=", "&=", "|=", "^=", "++", "--"
    };
    Cell result;
    std::string closers;
    for (const auto& token : Lexer(text).tokenize()) {
        const auto& word = token.value;
        if (token.type == TokenType::END_OF_FILE) break;
        if (token.type == TokenType::COMMENT) {
            result.trailingComment = word.compare(0, 2, "//") == 0;
            if (!result.trailingComment && (word.size() < 4 || word.compare(word.size() - 2, 2, "*/") != 0)) {
                result.incomplete = true;
            }
            continue;
        }
        result.trailingComment = false;
        if (result.empty) {
            result.empty = false;
            if (token.type == TokenType::KEYWORD || token.type == TokenType::IDENTIFIER) {
                result.statement = statements.count(word) != 0;
            } else if (token.type == TokenType::OPERATOR) {
                result.statement = word == "[@" || word == "[%" || word == "@";
            }
        }
        result.lastOperator.clear();
        if (token.type != TokenType::OPERATOR) continue;
        result.lastOperator = word;
        if (closers.empty() && (word == ";" || assignments.count(word))) result.statement = true;
        if (word == "(") closers += ')';
        else if (word == "{") closers += '}';
        else if (word == "[" || word == "[@" || word == "[%") closers += ']';
        else if (word == ")" || word == "}" || word == "]" || word == "%]") {
            if (closers.empty() || closers.back() != word.back()) return result;
            closers.pop_back();
        }
    }
    result.incomplete = result.incomplete || !closers.empty() || result.lastOperator == "=" ||
                        result.lastOperator == "->" || result.lastOperator == "=>";
    return result;
}

}

bool readReplCell(std::istream& input, std::ostream& output, std::string& cell) {
    cell.clear();
    for (;;) {
        output << (cell.empty() ? "tess> " : "... ") << std::flush;
        std::string line;
        if (!std::getline(input, line)) return false;
        if (cell.empty()) {
            auto start = line.find_first_not_of(" \t\r");
            if (start != std::string::npos && line[start] == ':') {
                cell = line.substr(start, line.find_last_not_of(" \t\r") - start + 1);
                return true;
            }
        } else {
            cell += '\n';
        }
        cell += line;
        if (!inspect(cell).incomplete) return true;
    }
}

std::string prepareReplCell(const std::string& cell) {
    const auto info = inspect(cell);
    if (info.empty) return {};
    if (info.lastOperator == ";") return cell;
    const auto body = info.trailingComment ? cell + "\n" : cell;
    if (!info.statement) return "println(" + body + ");";
    if (info.lastOperator == "}" || info.lastOperator == "%]") return cell;
    return body + ";";
}
