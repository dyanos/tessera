#include "parser.h"
#include "all_ast.h"
#include "type_checker.h"
#include "macro_parser_detail.h"
#include "codegen.h"

#include <iostream>

namespace {

macros::StructField describeField(const std::string& name, const Type* type, bool mutableField, bool hasDefault) {
    macros::StructField field{macros::baseName(name), "", mutableField, hasDefault, "", {}};
    if (!type) return field;
    field.type = TypeChecker::typeDisplayName(type);
    field.typeName = type->getName();
    if (auto* array = dynamic_cast<const ArrayType*>(type)) {
        field.typeName = "Array";
        field.typeArgs.push_back(TypeChecker::typeDisplayName(array->elementType.get()));
    } else if (auto* generic = dynamic_cast<const GenericType*>(type)) {
        for (const auto& arg : generic->typeArguments) field.typeArgs.push_back(TypeChecker::typeDisplayName(arg.get()));
    } else if (type->getKind() == Type::Kind::CLASS) {
        std::string base;
        std::vector<std::unique_ptr<Type>> args;
        if (templateInstanceArguments(type->getName(), &base, &args)) {
            field.typeName = base;
            for (const auto& arg : args) field.typeArgs.push_back(TypeChecker::typeDisplayName(arg.get()));
        }
    }
    return field;
}

size_t skipComments(const std::vector<Token>& tokens, size_t i) {
    while (i < tokens.size() && tokens[i].type == TokenType::COMMENT) ++i;
    return i;
}

bool isCallDelimiter(const Token& t) {
    return t.type == TokenType::OPERATOR && (t.value == "(" || t.value == "[" || t.value == "{");
}

[[noreturn]] void reportMacroError(const macros::MacroError& e, int expansion, bool quiet) {
    std::string message = std::string("Macro Error: ") + e.what() + " at line " + std::to_string(e.line) +
        ", column " + std::to_string(e.column) + macros::expansionNote(expansion);
    if (!quiet) std::cerr << message << std::endl;
    throw std::runtime_error(message);
}

}

bool macros::detail::describeStruct(const ASTNode* declaration, StructFields& fields) {
    fields = {};
    auto* structure = dynamic_cast<const ClassDeclarationNode*>(declaration);
    const bool reflectable = structure && structure->isStruct && !structure->isExternal;
    if (reflectable) {
        fields.name = macros::baseName(structure->name);
        fields.parent = macros::baseName(structure->superClassName);
        for (const auto& param : structure->constructorParams) {
            auto* field = dynamic_cast<ParameterNode*>(param.get());
            if (field) fields.entries.push_back(describeField(field->name, field->type.get(),
                field->isMutable, field->defaultValue != nullptr));
        }
        fields.constructorCount = static_cast<int32_t>(fields.entries.size());
        if (auto* body = dynamic_cast<ClassBodyNode*>(structure->body.get())) {
            for (const auto& member : body->fields) {
                auto* field = dynamic_cast<VariableDeclarationNode*>(member.get());
                if (field) fields.entries.push_back(describeField(field->name,
                    field->hasExplicitType ? field->type.get() : nullptr,
                    field->isMutable, field->initializer != nullptr));
            }
        }
    }
    return reflectable;
}

void macros::detail::insertMembers(std::vector<Token>& item, const std::vector<Token>& members, const Token& callSite) {
    size_t end = item.size();
    while (end && (item[end - 1].type == TokenType::COMMENT || item[end - 1].value == ";")) --end;
    if (!end || item[end - 1].type != TokenType::OPERATOR || item[end - 1].value != "}") {
        throw macros::MacroError("derived members require a declaration body", callSite.line, callSite.column);
    }
    item.insert(item.begin() + end - 1, members.begin(), members.end());
}

void Parser::collectMacroDefinitions() {
    try {
        macros::collectDefinitions(tokens);
    }
    catch (const macros::MacroError& e) {
        reportMacroError(e, 0, quietErrors);
    }
}

size_t Parser::parseFragment(int kind) {
    templateTypeParams = inheritedTemplateTypeParams;
    auto endsWithConsumedSemicolon = [&](size_t start) {
        return position > start && tokens[position - 1].type == TokenType::OPERATOR && tokens[position - 1].value == ";";
    };
    size_t start = position;
    switch (static_cast<macros::FragmentKind>(kind)) {
    case macros::FragmentKind::Expr:
        parseExpression();
        if (endsWithConsumedSemicolon(start)) --position;
        break;
    case macros::FragmentKind::Ty:
        parseType();
        break;
    case macros::FragmentKind::Pat:
        parsePattern();
        break;
    case macros::FragmentKind::Block:
        expect(TokenType::OPERATOR, "{");
        parseBlock();
        break;
    case macros::FragmentKind::Stmt:
        parseStatementWithoutLine();
        if (endsWithConsumedSemicolon(start)) --position;
        break;
    case macros::FragmentKind::Item:
        parseTopStatement();
        if (endsWithConsumedSemicolon(start)) --position;
        break;
    default:
        error("unsupported fragment kind");
    }
    return position;
}

bool Parser::atMacroCall() const {
    size_t i = skipComments(tokens, position);
    if (i + 2 >= tokens.size()) return false;
    const Token& name = tokens[i];
    if (name.type != TokenType::IDENTIFIER) return false;
    if (tokens[i + 1].type != TokenType::OPERATOR || tokens[i + 1].value != "!") return false;
    if (!isCallDelimiter(tokens[i + 2])) return false;
    const macros::MacroDef* def = macros::registry().find(name.value);
    return def && (def->proc == macros::ProcKind::None || def->proc == macros::ProcKind::FunctionLike);
}

void Parser::skipMacroCall() {
    position = skipComments(tokens, position);
    position = macros::matchingClose(tokens, position + 2) + 1;
}

void Parser::expandMacroCall(bool expressionPosition) {
    position = skipComments(tokens, position);
    const size_t start = position;
    const Token callSite = tokens[start];
    const macros::MacroDef* def = macros::registry().find(callSite.value);
    if (def->typed) {
        if (tokens[start + 2].value != "(") error("typed macro requires parenthesized arguments");
        tokens[start].value = "$typed_" + macros::baseName(callSite.value);
        tokens.erase(tokens.begin() + static_cast<std::ptrdiff_t>(start + 1));
        return;
    }
    std::vector<Token> result;
    size_t close = 0;
    try {
        close = macros::matchingClose(tokens, start + 2);
        std::vector<Token> args(tokens.begin() + static_cast<std::ptrdiff_t>(start + 3),
                                tokens.begin() + static_cast<std::ptrdiff_t>(close));
        if (def->proc == macros::ProcKind::FunctionLike) {
            result = macros::expandProc(*def, args, {}, callSite, callSite.expansion);
        }
        else {
            const std::vector<std::string> params = templateTypeParams;
            macros::FragmentParser fragmentParser = [params](macros::FragmentKind kind, std::vector<Token>& slice) {
                Parser sub(slice);
                sub.fragmentMode = true;
                sub.quietErrors = true;
                sub.inheritedTemplateTypeParams = params;
                return sub.parseFragment(static_cast<int>(kind));
            };
            result = macros::expand(*def, args, callSite, callSite.expansion, fragmentParser);
        }
    }
    catch (const macros::MacroError& e) {
        reportMacroError(e, callSite.expansion, quietErrors);
    }

    bool wrap = expressionPosition;
    if (wrap && result.size() >= 3 && result[0].type == TokenType::IDENTIFIER && result[1].type == TokenType::OPERATOR &&
        result[1].value == "!" && isCallDelimiter(result[2]) && macros::matchingClose(result, 2) == result.size() - 1) {
        wrap = false;
    }
    if (wrap && result.size() == 1) {
        wrap = false;
    }
    if (!wrap && tokens[start + 2].value != "{") {
        size_t after = skipComments(tokens, close + 1);
        if (after < tokens.size()) {
            const Token& next = tokens[after];
            wrap = next.type == TokenType::OPERATOR && next.value != ";" && next.value != "}";
        }
    }
    if (wrap && result.empty()) {
        position = start;
        error("macro '" + callSite.value.substr(0, callSite.value.find(macros::kMarkSeparator)) +
              "!' expands to nothing in expression position");
    }
    std::vector<Token> replacement;
    int expansion = result.empty() ? callSite.expansion : result.front().expansion;
    if (wrap) {
        Token open{TokenType::OPERATOR, "(", callSite.line, callSite.column};
        open.expansion = expansion;
        replacement.push_back(open);
    }
    replacement.insert(replacement.end(), result.begin(), result.end());
    if (wrap) {
        Token closeParen{TokenType::OPERATOR, ")", callSite.line, callSite.column};
        closeParen.expansion = expansion;
        replacement.push_back(closeParen);
    }
    tokens.erase(tokens.begin() + static_cast<std::ptrdiff_t>(start),
                 tokens.begin() + static_cast<std::ptrdiff_t>(close + 1));
    tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(start), replacement.begin(), replacement.end());
    position = start;
}

bool Parser::atMacroAttribute() const {
    size_t i = skipComments(tokens, position);
    if (i + 1 >= tokens.size()) return false;
    if (tokens[i].type != TokenType::OPERATOR || tokens[i].value != "[@") return false;
    const Token& name = tokens[i + 1];
    if (name.type != TokenType::IDENTIFIER) return false;
    if (name.value == "Derive") {
        if (i + 2 >= tokens.size() || tokens[i + 2].value != "(") return false;
        size_t close = macros::matchingClose(tokens, i + 2);
        for (size_t k = i + 3; k < close; ++k) {
            if (tokens[k].type != TokenType::IDENTIFIER) continue;
            const macros::MacroDef* def = macros::registry().find(tokens[k].value);
            if (def && def->proc == macros::ProcKind::Derive) return true;
        }
        return false;
    }
    const macros::MacroDef* def = macros::registry().find(name.value);
    return def && def->proc == macros::ProcKind::Attribute;
}

void Parser::expandMacroAttribute() {
    position = skipComments(tokens, position);
    const size_t attrStart = position;
    const Token callSite = tokens[attrStart + 1];
    size_t attrClose = 0;
    std::vector<Token> args;
    try {
        size_t i = attrStart + 2;
        if (i < tokens.size() && tokens[i].value == "(") {
            size_t close = macros::matchingClose(tokens, i);
            args.assign(tokens.begin() + static_cast<std::ptrdiff_t>(i + 1), tokens.begin() + static_cast<std::ptrdiff_t>(close));
            i = close + 1;
        }
        if (i >= tokens.size() || tokens[i].value != "]") {
            throw macros::MacroError("expected ']' after a macro attribute", callSite.line, callSite.column);
        }
        attrClose = i;
    }
    catch (const macros::MacroError& e) {
        reportMacroError(e, callSite.expansion, quietErrors);
    }

    const size_t itemStart = attrClose + 1;
    position = itemStart;
    auto declaration = parseTopStatement();
    macros::StructFields fields;
    const bool reflectable = macros::detail::describeStruct(declaration.get(), fields);
    const size_t itemEnd = position;
    std::vector<Token> item(tokens.begin() + static_cast<std::ptrdiff_t>(itemStart),
                            tokens.begin() + static_cast<std::ptrdiff_t>(itemEnd));

    std::vector<Token> replacement;
    try {
        if (callSite.value == "Derive") {
            std::vector<Token> members;
            std::vector<Token> functions;
            bool needName = true;
            for (const Token& t : args) {
                if (t.type == TokenType::COMMENT) continue;
                if (!needName) {
                    if (t.type != TokenType::OPERATOR || t.value != ",")
                        throw macros::MacroError("expected ',' between derive names", t.line, t.column);
                    needName = true;
                    continue;
                }
                if (t.type != TokenType::IDENTIFIER)
                    throw macros::MacroError("expected a derive name", t.line, t.column);
                needName = false;
                const macros::MacroDef* def = macros::registry().find(t.value);
                if (!def || def->proc != macros::ProcKind::Derive) {
                    throw macros::MacroError("unknown derive macro '" + macros::baseName(t.value) + "'", t.line, t.column);
                }
                std::vector<Token> out = macros::expandProc(*def, {}, item, t, callSite.expansion, reflectable ? &fields : nullptr);
                size_t start = 0;
                if (out.size() >= 2 && out[0].type == TokenType::IDENTIFIER &&
                    macros::baseName(out[0].value) == "members" && out[1].value == "{") {
                    const size_t close = macros::matchingClose(out, 1);
                    members.insert(members.end(), out.begin() + 2, out.begin() + close);
                    start = close + 1;
                }
                functions.insert(functions.end(), out.begin() + start, out.end());
            }
            replacement = item;
            if (!members.empty()) {
                macros::detail::insertMembers(replacement, members, callSite);
            }
            replacement.insert(replacement.end(), functions.begin(), functions.end());
        }
        else {
            const macros::MacroDef* def = macros::registry().find(callSite.value);
            replacement = macros::expandProc(*def, args, item, callSite, callSite.expansion);
        }
    }
    catch (const macros::MacroError& e) {
        reportMacroError(e, callSite.expansion, quietErrors);
    }
    tokens.erase(tokens.begin() + static_cast<std::ptrdiff_t>(attrStart),
                 tokens.begin() + static_cast<std::ptrdiff_t>(itemEnd));
    tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(attrStart), replacement.begin(), replacement.end());
    position = attrStart;
}
