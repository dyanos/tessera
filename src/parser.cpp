#include "integer_literal.h"
#include "parser.h"
#include "macro_expander.h"
#include "LatexMathEqParser.h"
#include "utils.h"

#include <iostream>
#include <cerrno>
#include <cstdlib>
#include <algorithm>

#include "all_ast.h"
#include "enum_nodes.h"
#include "interfaces.h"
#include "intrinsics.h"
#include "absolute_memory.h"
#include "source_map.h"


// parser占쏙옙占쏙옙占쏙옙 parsing占쏙옙 占쏙옙占쏙옙構占? symbol 占쏙옙占?占쏙옙 占싯삼옙占쏙옙 codegen占쌀띰옙 占쏙옙占?
Parser::Parser(std::vector<Token>& tokens)
	: tokens(tokens), position(0), operatorGroups(builtinOperatorGroups()) {
    for (const auto* op : {"*", "**", "/", "%", "@", "inner", "outer", "tensor", "intersect", "div", "mod"})
        infixGroups.emplace(op, "Multiplication");
    for (const auto* op : {"+", "-", "union", "diff", "without", "symdiff"})
        infixGroups.emplace(op, "Addition");
    for (const auto* op : {"<<", ">>"}) infixGroups.emplace(op, "Shift");
    operatorGroups.at("Multiplication").lower.insert("Shift");
}

void Parser::collectOperatorDeclarations() {
    std::vector<std::pair<std::string, std::string>> lowerThan;
    std::unordered_set<std::string> symbols;
    size_t maxLength = 0;
    int depth = 0;
    bool found = false;
    auto identifier = [&]() {
        expect(TokenType::IDENTIFIER);
        return previous().value;
    };
    auto adjacent = [](const Token& a, const Token& b) {
        return a.line == b.line && a.column + static_cast<int>(a.value.size()) == b.column;
    };
    while (!isAtEnd()) {
        const auto start = position;
        if (depth == 0 && checkWord("precedencegroup") && peek(1).type == TokenType::IDENTIFIER) {
            advance();
            auto name = identifier();
            if (!operatorGroups.emplace(name, OperatorGroup{}).second)
                error("Duplicate precedence group " + name);
            auto& group = operatorGroups.at(name);
            expect(TokenType::OPERATOR, "{");
            bool hasAssociativity = false;
            while (!match(TokenType::OPERATOR, "}")) {
                const auto field = identifier();
                expect(TokenType::OPERATOR, ":");
                if (field == "associativity") {
                    if (hasAssociativity) error("Duplicate associativity");
                    hasAssociativity = true;
                    if (!checkWord("left") && !checkWord("right") && !checkWord("none"))
                        error("Expected left, right or none");
                    group.associativity = advance().value;
                } else if (field == "higherThan" || field == "lowerThan") {
                    do {
                        auto target = identifier();
                        if (field == "higherThan") group.lower.insert(target);
                        else lowerThan.emplace_back(target, name);
                    } while (match(TokenType::OPERATOR, ","));
                } else error("Unknown precedence group field " + field);
                expect(TokenType::OPERATOR, ";");
            }
        } else if (depth == 0 && (checkWord("prefix") || checkWord("postfix") || checkWord("infix"))
                && peek(1).type == TokenType::KEYWORD && peek(1).value == "operator") {
            const auto fixity = advance().value;
            advance();
            std::string symbol;
            const auto first = position;
            while (check(TokenType::OPERATOR) && (position == first || adjacent(previous(), peek()))) {
                const auto& part = peek().value;
                if (part.empty() || (static_cast<unsigned char>(part.front()) < 128 &&
                    part.find_first_not_of("+-*/%&|^~!=<>@") != std::string::npos)) break;
                symbol += advance().value;
            }
            if (symbol.empty()) error("Expected operator symbol");
            if (position == first + 1 && static_cast<unsigned char>(symbol.front()) < 128) {
                if (fixity != "prefix" || (symbol != "~" && symbol != "!" && symbol != "+" &&
                    symbol != "-" && symbol != "*")) error("Cannot redeclare built-in operator " + symbol);
            }
            if (!symbols.insert(symbol).second) error("Duplicate operator declaration " + symbol);
            maxLength = std::max(maxLength, symbol.size());
            if (fixity == "infix") {
                expect(TokenType::OPERATOR, ":");
                infixGroups.emplace(symbol, identifier());
            } else {
                (fixity == "prefix" ? customPrefix : customPostfix).insert(symbol);
            }
            expect(TokenType::OPERATOR, ";");
        } else {
            if (check(TokenType::OPERATOR, "{")) ++depth;
            if (check(TokenType::OPERATOR, "}") && depth) --depth;
            advance();
            continue;
        }
        found = true;
        for (auto i = start; i < position; ++i) tokens[i].type = TokenType::COMMENT;
    }
    position = 0;
    if (!found) return;
    for (const auto& [higher, lower] : lowerThan) {
        if (!operatorGroups.count(higher)) error("Unknown precedence group " + higher);
        operatorGroups.at(higher).lower.insert(lower);
    }
    std::string diagnostic;
    if (!resolveOperatorGroups(operatorGroups, diagnostic)) error(diagnostic);
    for (const auto& [symbol, group] : infixGroups)
        if (!operatorGroups.count(group)) error("Unknown precedence group " + group);
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].type != TokenType::OPERATOR) continue;
        auto candidate = tokens[i].value;
        size_t end = i;
        for (size_t j = i + 1; j < tokens.size() && candidate.size() < maxLength &&
                tokens[j].type == TokenType::OPERATOR && adjacent(tokens[j - 1], tokens[j]); ++j) {
            candidate += tokens[j].value;
            if (symbols.count(candidate)) end = j;
        }
        for (auto j = i + 1; j <= end; ++j) {
            tokens[i].value += tokens[j].value;
            tokens[j].type = TokenType::COMMENT;
        }
        i = end;
    }
    tokens.erase(std::remove_if(tokens.begin(), tokens.end(), [](const Token& token) {
        return token.type == TokenType::COMMENT;
    }), tokens.end());
}

void Parser::validateGlobalOperator(const FunctionDeclarationNode& function) {
    const auto op = function.name.substr(8);
    const auto count = function.parameters.size();
    if (count == 1 && (customPrefix.count(op) || customPostfix.count(op) ||
            op == "+" || op == "-" || op == "!" || op == "~" || op == "*")) return;
    if (count == 2 && (infixGroups.count(op) || op == "<" || op == ">" || op == "<=" ||
            op == ">=" || op == "==" || op == "!=" || op == "&" || op == "|" || op == "^")) return;
    error("Undeclared operator or wrong operand count for " + op);
}

std::unique_ptr<ASTNode> Parser::parse(bool recover) {
	recoverErrors = recover;
	tokens.erase(std::remove_if(tokens.begin(), tokens.end(), [](const Token& token) {
		return token.type == TokenType::COMMENT;
	}), tokens.end());
	auto program = std::make_unique<ProgramNode>();
	collectMacroDefinitions();
    collectOperatorDeclarations();
	while (!isAtEnd()) {
		if (check(TokenType::OPERATOR, "[%")) {
			parseSpecificationDeclarations(program->statements);
			continue;
		}
		auto stmt = parseNextStatement(true);
		for (auto& child : nestedDeclarations) {
			program->statements.push_back(std::move(child));
		}
		nestedDeclarations.clear();
		if (stmt) {
			program->statements.push_back(std::move(stmt));
		}
	}
	if (syntaxErrors) throw std::runtime_error(std::to_string(syntaxErrors) + " syntax error(s)");
	return program;
}

namespace {
size_t expandMathBlock(std::vector<Token>& tokens, size_t start) {
    std::vector<Token> result;
    size_t i = start + 2;
    auto op = [&](const char* value) {
        return i < tokens.size() && tokens[i].type == TokenType::OPERATOR && tokens[i].value == value;
    };
    auto emit = [&](TokenType type, const char* value, const Token& at) {
        result.push_back({type, value, at.line, at.column, at.expansion});
    };
    auto fail = [&](const char* reason) {
        throw std::runtime_error("math block at line " + std::to_string(tokens[std::min(i, tokens.size()-1)].line) + ": " + reason);
    };
    while (!op("}")) {
        if (i >= tokens.size() || tokens[i].type == TokenType::END_OF_FILE) fail("expected '}'");
        if (op(";")) { ++i; continue; }
        const auto& first = tokens[i];
        const bool returning = first.type == TokenType::KEYWORD && first.value == "return";
        if (returning) result.push_back(tokens[i++]);
        else {
            if (op("\\")) ++i;
            if (i >= tokens.size() || tokens[i].type != TokenType::IDENTIFIER) fail("expected a variable or return");
            size_t target = i++;
            if (op("[")) {
                int brackets = 0;
                do {
                    if (i >= tokens.size() || op("}")) fail("expected ']'");
                    if (op("[")) ++brackets;
                    if (op("]")) --brackets;
                    ++i;
                } while (brackets);
            }
            const size_t targetEnd = i;
            if (op(":")) {
                if (i != target + 1) fail("cannot declare a slice");
                emit(TokenType::KEYWORD, "val", first);
                ++i;
            }
            if (!op("=")) fail("expected ':=' or '='");
            result.insert(result.end(), tokens.begin()+target, tokens.begin()+targetEnd);
            result.push_back(tokens[i++]);
        }
        emit(TokenType::OPERATOR, "$", first);
        const size_t begin = i;
        if (i < tokens.size() && tokens[i].line != tokens[i-1].line) fail("expected expression on the same line");
        std::vector<std::string> closing;
        while (i < tokens.size() && tokens[i].type != TokenType::END_OF_FILE) {
            if (closing.empty() && (op("}") || op(";") || (i > begin && tokens[i].line != tokens[i-1].line))) break;
            if (op("(")) closing.push_back(")");
            else if (op("[")) closing.push_back("]");
            else if (op("{")) closing.push_back("}");
            else if (op(")") || op("]") || op("}")) {
                if (closing.empty() || closing.back() != tokens[i].value) fail("mismatched delimiter");
                closing.pop_back();
            }
            result.push_back(tokens[i++]);
        }
        if (!closing.empty() || begin == i) fail("incomplete expression");
        emit(TokenType::OPERATOR, "$", tokens[i-1]);
        emit(TokenType::OPERATOR, ";", tokens[i-1]);
    }
    tokens.erase(tokens.begin()+start, tokens.begin()+i+1);
    tokens.insert(tokens.begin()+start, result.begin(), result.end());
    return result.size();
}
}

std::unique_ptr<ASTNode> Parser::parseNextStatement(bool topLevel) {
	const size_t start = position;
	const size_t savedStack = positionStack.size();
	const int savedDepth = specificationParseDepth;
	try {
        if (check(TokenType::IDENTIFIER, "math") && peek(1).type == TokenType::OPERATOR && peek(1).value == "{") {
            if (!expandMathBlock(tokens, position)) return nullptr;
        }
		return topLevel ? parseLocated(&Parser::parseTopStatement) : parseStatement();
	}
	catch (const SyntaxError&) {
		if (!recoverErrors) throw;
		++syntaxErrors;
		positionStack.resize(savedStack);
		specificationParseDepth = savedDepth;
		if (topLevel) {
			templateTypeParams.clear();
			classScopes.clear();
			nestedDeclarations.clear();
		}
		int braces = 0;
		for (size_t i = start; i < position; ++i) {
			if (tokens[i].type != TokenType::OPERATOR) continue;
			if (tokens[i].value == "{") ++braces;
			if (tokens[i].value == "}" && braces) --braces;
		}
		if (checkWord("effects") && peek(1).value == "{") position += 2;
		while (!isAtEnd()) {
			if (!braces && position > start && (check(TokenType::KEYWORD, "def") ||
				check(TokenType::KEYWORD, "var") || check(TokenType::KEYWORD, "val") ||
				check(TokenType::KEYWORD, "return") || check(TokenType::KEYWORD, "class") ||
				check(TokenType::KEYWORD, "struct"))) break;
			if (check(TokenType::OPERATOR, "}")) {
				if (!braces && !topLevel) break;
				advance();
				if (!braces || --braces == 0) break;
				continue;
			}
			if (check(TokenType::OPERATOR, "{")) ++braces;
			const bool end = !braces && check(TokenType::OPERATOR, ";");
			advance();
			if (end) break;
		}
		return nullptr;
	}
}

std::unique_ptr<Type> Parser::parseType() {
    auto type = parseTypePrimary();
    if (match(TokenType::OPERATOR, "?")) {
        std::unique_ptr<Type> option = std::make_unique<ClassType>("Option");
        std::vector<std::unique_ptr<Type>> args;
        args.push_back(std::move(type));
        return std::make_unique<GenericType>(option, args);
    }
    return type;
}

std::unique_ptr<Type> Parser::parseTypePrimary() {
    // Parenthesized type: `(A, B) => C` is a function type; `(T1, …, Tn)` is a tuple (multiple
    // return); a single `(T)` is just a grouping. The `=> ` check disambiguates from function types.
    if (match(TokenType::OPERATOR, "(")) {
        std::vector<std::unique_ptr<Type>> elems;
        if (!check(TokenType::OPERATOR, ")")) {
            elems.push_back(parseType());
            while (match(TokenType::OPERATOR, ",")) {
                elems.push_back(parseType());
            }
        }
        expect(TokenType::OPERATOR, ")");
        if (match(TokenType::OPERATOR, "=>")) {
            auto returnType = parseType();
            return std::make_unique<FunctionType>(elems, returnType);
        }
        if (elems.size() == 1) {
            return std::move(elems[0]);
        }
        return std::make_unique<TupleType>(std::move(elems));
    }

    if (match(TokenType::KEYWORD, "box")) {
        return std::make_unique<BoxType>(parseType());
    }

    if (match(TokenType::OPERATOR, "&")) {
        bool isMutableBorrow = match(TokenType::KEYWORD, "mut");
        return std::make_unique<BorrowType>(parseType(), isMutableBorrow);
    }

    if (match(TokenType::KEYWORD, "unsafe")) {
        expect(TokenType::OPERATOR, "*");
        return std::make_unique<UnsafePointerType>(parseType());
    }

	if (match(TokenType::IDENTIFIER) || match(TokenType::KEYWORD, "mut")) {
		std::string typeName = parseTypeName();
		const std::string plainTypeName = macros::baseName(typeName);

		// Check if this identifier is a template type parameter
		for (const auto& tp : templateTypeParams) {
			if (typeName == tp) {
				return std::make_unique<TypeVariableType>(typeName);
			}
		}

		std::unique_ptr<Type> baseType;
		if (fixedIntegerWidth(plainTypeName) || plainTypeName == "bool" || plainTypeName == "Int" ||
			plainTypeName == "Float" ||
			plainTypeName == "Double" ||
			plainTypeName == "Real" ||
			plainTypeName == "Unit" ||
			plainTypeName == "Void" ||
			plainTypeName == "Char" ||
			plainTypeName == "Boolean" ||
			plainTypeName == "Bool" ||
			plainTypeName == "Long" ||
			plainTypeName == "Natural" ||
			plainTypeName == "Integer" ||
			plainTypeName == "Short" ||
			plainTypeName == "Byte" ||
			plainTypeName == "String") {
			// `Real` is the math-oriented alias for a 64-bit float (getLLVMType maps it to double,
			// and it is the declared result type of sum/mean/norm/approxEq). Without it here, a
			// `val x: Real` was parsed as a reference ClassType and later loaded as a pointer,
			// dereferencing the double's bit pattern as an address and crashing.
			baseType = std::make_unique<BasicType>(plainTypeName);
		}
		else {
			baseType = std::make_unique<ClassType>(typeName);
		}

		if (match(TokenType::OPERATOR, "[")) {
			auto tempArgsType = parseType();
			expect(TokenType::OPERATOR, "]");
			std::vector<std::unique_ptr<Type>> typeArgs;
			typeArgs.push_back(tempArgsType->clone());
			return std::make_unique<GenericType>(baseType, typeArgs);
		}

		// ClassName<Type, ...> syntax for template class instantiation types
		if (match(TokenType::OPERATOR, "<")) {
			std::vector<std::unique_ptr<Type>> typeArgs;
			do {
				if (plainTypeName == "Tensor" && !typeArgs.empty() && match(TokenType::OPERATOR, ":")) {
					if (!check(TokenType::IDENTIFIER) || peek().value.size() < 2 || peek().value.front() != '_') {
						error("Expected a tensor dimension name beginning with '_' after ':'");
					}
					typeArgs.push_back(std::make_unique<TensorAxisType>(TensorAxisType::Form::Symbol, ":" + advance().value));
				} else {
					typeArgs.push_back(parseTemplateArgumentAsType());
				}
			} while (match(TokenType::OPERATOR, ","));
			expectClosingAngle();
			return std::make_unique<GenericType>(baseType, typeArgs);
		}

		return baseType;
	}
	else {
		error("Expected type after ':'");
		return std::make_unique<UnknownType>();
	}
}

std::unique_ptr<Type> Parser::parseTemplateArgumentAsType() {
    if (check(TokenType::IDENTIFIER) || check(TokenType::OPERATOR, "(")) {
        return parseType();
    }

    if (match(TokenType::INTEGER_LITERAL) ||
        match(TokenType::HEX_LITERAL) ||
        match(TokenType::BINARY_LITERAL) ||
        match(TokenType::OCTAL_LITERAL)) {
        const auto& token = previous();
        const IntegerLiteral literal(token.type, token.value);
        errno = 0;
        const auto number = std::strtoll(literal.digits, nullptr, literal.base);
        if (errno == ERANGE) error("Integer template argument exceeds Long range");
        return std::make_unique<TypeVariableType>(std::to_string(number));
    }

    if (match(TokenType::FLOAT_LITERAL) || match(TokenType::EXPONENTIAL_LITERAL)) {
        return std::make_unique<TypeVariableType>(previous().value);
    }

    if (match(TokenType::BOOLEAN_LITERAL)) {
        return std::make_unique<TypeVariableType>(previous().value);
    }

    error("Expected template argument");
    return std::make_unique<UnknownType>();
}

// enum Name[<T, ...>] { Variant[(field: Type, ...)], ...  [def method(...) ...] }
std::unique_ptr<ASTNode> Parser::parseEnumDeclaration() {
	auto node = std::make_unique<EnumDeclarationNode>();
	node->line = previous().line;
	node->column = previous().column;
	if (!matchIdentifierName()) {
		error("Expected enum name after 'enum'");
		return nullptr;
	}
	node->name = previous().value;
	if (match(TokenType::OPERATOR, "<")) {
		do {
			match(TokenType::KEYWORD, "typename");
			expect(TokenType::IDENTIFIER);
			node->typeParameters.push_back(previous().value);
		} while (match(TokenType::OPERATOR, ","));
		expectClosingAngle();
	}
	if (matchWord("implements")) {
		do {
			expect(TokenType::IDENTIFIER);
			node->interfaces.push_back(previous().value);
		} while (match(TokenType::OPERATOR, ","));
	}
	// Restored however this function is left (an error throws out of the parser).
	struct RestoreTypeParams {
		std::vector<std::string>& target;
		std::vector<std::string> saved;
		~RestoreTypeParams() { target = saved; }
	} restoreTypeParams{templateTypeParams, templateTypeParams};
	templateTypeParams = node->typeParameters;
	expect(TokenType::OPERATOR, "{");
	while (!check(TokenType::OPERATOR, "}") && !check(TokenType::KEYWORD, "def") &&
		   !check(TokenType::KEYWORD, "override")) {
		if (isAtEnd()) {
			error("Unterminated enum declaration");
			return nullptr;
		}
		if (match(TokenType::OPERATOR, ",") || match(TokenType::OPERATOR, ";")) continue;
		if (!matchIdentifierName()) {
			error("Expected a variant name in enum '" + node->name + "'");
			return nullptr;
		}
		EnumDeclarationNode::Variant variant;
		variant.name = previous().value;
		variant.line = previous().line;
		if (match(TokenType::OPERATOR, "(")) {
			variant.fields = parseParameterList();
			expect(TokenType::OPERATOR, ")");
		}
		node->variants.push_back(std::move(variant));
	}
	while (!check(TokenType::OPERATOR, "}")) {
		if (isAtEnd()) {
			error("Unterminated enum declaration");
			return nullptr;
		}
		if (match(TokenType::OPERATOR, ";")) continue;
		const bool isOverride = match(TokenType::KEYWORD, "override");
		expect(TokenType::KEYWORD, "def");
		auto method = parseFunctionDeclaration();
		method->isOverride = isOverride;
		node->methods.push_back(std::move(method));
	}
	expect(TokenType::OPERATOR, "}");
	return node;
}

// interface Name { def m(params): T; def n(): T = default; ... }
std::unique_ptr<ASTNode> Parser::parseInterfaceDeclaration() {
	auto node = std::make_unique<InterfaceDeclarationNode>();
	node->line = previous().line;
	node->column = previous().column;
	expect(TokenType::IDENTIFIER);
	node->name = previous().value;
	expect(TokenType::OPERATOR, "{");
	while (!check(TokenType::OPERATOR, "}")) {
		if (isAtEnd()) {
			error("Unterminated interface declaration");
			return nullptr;
		}
		if (match(TokenType::OPERATOR, ";")) continue;
		expect(TokenType::KEYWORD, "def");
		auto method = parseFunctionDeclaration(false, true);
		node->methods.push_back(std::move(method));
	}
	expect(TokenType::OPERATOR, "}");
	return node;
}

std::vector<std::string> Parser::parseTemplateParameters() {
	std::vector<std::string> params;
	currentTemplateParams.clear();
	expect(TokenType::OPERATOR, "<");
	do {
		if (match(TokenType::KEYWORD, "typename") || match(TokenType::KEYWORD, "class")) {
			expect(TokenType::IDENTIFIER);
			std::string name = previous().value;
			params.push_back(name);
			TemplateParam param(name);
			if (match(TokenType::OPERATOR, ":")) {  // `T: Shape + Show`
				do {
					expect(TokenType::IDENTIFIER);
					param.bounds.push_back(previous().value);
				} while (match(TokenType::OPERATOR, "+"));
			}
			currentTemplateParams.push_back(param);
		}
		else if (check(TokenType::IDENTIFIER)) {
			// Non-type template parameter: e.g. "Int N"
			std::string typeName = peek().value;
			// Check if it's a known type name (for non-type param)
			if (typeName == "bool") typeName = "Bool";
			if (fixedIntegerWidth(typeName) || typeName == "Int" || typeName == "Long" || typeName == "Short" ||
				typeName == "Byte" || typeName == "Boolean" || typeName == "Bool") {
				advance(); // consume type name
				expect(TokenType::IDENTIFIER);
				std::string paramName = previous().value;
				params.push_back(paramName);
				currentTemplateParams.push_back(TemplateParam(paramName, std::make_unique<BasicType>(typeName)));
			}
			else {
				error("Expected 'typename', 'class', or a type name in template parameter list");
				break;
			}
		}
		else {
			error("Expected 'typename', 'class', or a type name in template parameter list");
			break;
		}
	} while (match(TokenType::OPERATOR, ","));
	expect(TokenType::OPERATOR, ">");
	return params;
}

std::unique_ptr<ASTNode> Parser::parseTopStatement() {
    if (check(TokenType::KEYWORD, "unsafe") && peek(1).value == "region") {
        if (!tessmem::compilation().enabled || fragmentMode || peek().expansion || peek(1).expansion)
            error("memory regions require a direct declaration in an LLVM AOT source file");
        tessmem::compilation().used = true;
        auto declaration = std::make_unique<tessmem::Declaration>();
        auto& region = declaration->region;
        auto identifier = [&]() {
            expect(TokenType::IDENTIFIER);
            return previous().value;
        };
        auto number = [&]() {
            if (!check(TokenType::INTEGER_LITERAL) && !check(TokenType::HEX_LITERAL) &&
                !check(TokenType::OCTAL_LITERAL) && !check(TokenType::BINARY_LITERAL))
                error("expected a memory region integer literal");
            return tessmem::parseUnsigned(advance().value);
        };
        advance();
        expect(TokenType::IDENTIFIER, "region");
        region.name = identifier();
        expect(TokenType::OPERATOR, "=");
        expect(TokenType::IDENTIFIER, "std");
        expect(TokenType::OPERATOR, ".");
        expect(TokenType::IDENTIFIER, "memory");
        expect(TokenType::OPERATOR, ".");
        region.kind = identifier();
        if (region.kind != "mmio" && region.kind != "ram") error("expected std.memory.mmio or std.memory.ram");
        expect(TokenType::OPERATOR, "(");
        region.base = number();
        expect(TokenType::OPERATOR, ",");
        region.bytes = number();
        expect(TokenType::OPERATOR, ",");
        region.type = identifier();
        tessmem::widthOf(region.type);
        expect(TokenType::OPERATOR, ",");
        region.mode = identifier();
        if (region.mode != "ro" && region.mode != "wo" && region.mode != "rw") error("expected ro, wo or rw");
        expect(TokenType::OPERATOR, ")");
        expect(TokenType::OPERATOR, ";");
        return declaration;
    }
    if (match(TokenType::OPERATOR, ";")) {
        return nullptr;
    }
	if (atMacroAttribute()) {
		if (fragmentMode) {
			error("macro attribute inside a macro fragment");
		}
		expandMacroAttribute();
		return nullptr;
	}
	if (atMacroCall()) {
		if (fragmentMode) {
			skipMacroCall();
		}
		else {
			expandMacroCall(false);
		}
		return nullptr;
	}

	auto attributeNode = parseAnnotationStatement();

	// Handle template declarations
	if (match(TokenType::KEYWORD, "template")) {
		auto templateNode = std::make_unique<TemplateDeclarationNode>();
		templateNode->typeParameters = parseTemplateParameters();
		templateNode->templateParams = currentTemplateParams;

		// Set active template type params for parseType()
		templateTypeParams = templateNode->typeParameters;

		// Parse the inner declaration (def, class, or struct)
		if (match(TokenType::KEYWORD, "def")) {
			const bool isOperator = check(TokenType::KEYWORD, "operator");
			auto function = parseFunctionDeclaration();
			if (isOperator) validateGlobalOperator(*function);
			templateNode->declaration = std::move(function);
		}
		else if (match(TokenType::KEYWORD, "class")) {
			templateNode->declaration = parseClassDeclaration();
		}
		else if (match(TokenType::KEYWORD, "struct")) {
			auto structNode = parseClassDeclaration();
			structNode->isStruct = true;
			templateNode->declaration = std::move(structNode);
		}
		else {
			error("Expected 'def', 'class', or 'struct' after template parameters");
		}

		// Clear active template type params
		templateTypeParams.clear();
		return templateNode;
	}

	if (match(TokenType::KEYWORD, "enum")) {
		return parseEnumDeclaration();
	}
	// `interface` is a word only here (before a name and a `{`), so it stays usable as an identifier.
	if (checkWord("interface") && peek(1).type == TokenType::IDENTIFIER &&
		peek(2).type == TokenType::OPERATOR && peek(2).value == "{") {
		advance();
		return parseInterfaceDeclaration();
	}

	// Handle constexpr modifier
	const auto marker = peek();
	bool isConstexpr = false;
	if (check(TokenType::KEYWORD, "constexpr") && peek(1).value != "(") {
        if (peek(1).type != TokenType::KEYWORD ||
            (peek(1).value != "val" && peek(1).value != "var" && peek(1).value != "def"))
			error("Expected def, val or var after constexpr");
		isConstexpr = true;
		advance();
	}

	bool isExternal = false;
	if (check(TokenType::KEYWORD, "external")) {
		isExternal = true;
		advance();
	}

	bool isAsyncFunction = false;
	// `async` is a declaration modifier only before `def`; otherwise it starts an `async call`.
	if (check(TokenType::KEYWORD, "async") && peek(1).type == TokenType::KEYWORD &&
	    (peek(1).value == "def" || peek(1).value == "unsafe")) {
		isAsyncFunction = true;
		advance();
	}

	bool isUnsafeFunction = false;
	if (check(TokenType::KEYWORD, "unsafe")) {
		isUnsafeFunction = true;
		advance();
		if (!check(TokenType::KEYWORD, "def")) {
			error("'unsafe' modifier is only valid on function declarations");
		}
	}

	std::unique_ptr<ASTNode> node = nullptr;
	if (match(TokenType::KEYWORD, "import")) {
		if (isExternal) {
			error("Import statement cannot be marked as external");
		}

		if (attributeNode) {
			error("Import statement cannot have attributes");
		}

        const auto token = previous();
        auto importNode = parseImportStatement();
        if (importNode->path == std::vector<std::string>{"std", "memory"}) {
            const auto source = sourceLocationOf(token.line);
            if (token.expansion || !tessmem::compilation().directImports.count({source.file, source.line}))
                error("std.memory requires a direct standard library import");
            tessmem::compilation().imports.insert(source.file);
            return nullptr;
        }
        node = std::move(importNode);
    }
    else if (match(TokenType::KEYWORD, "class") || match(TokenType::KEYWORD, "struct")) {
        const bool isStruct = previous().value == "struct";
        auto declaration = parseClassDeclaration(isExternal);
        declaration->isExternal = isExternal;
        declaration->isStruct = isStruct;
        node = std::move(declaration);
    }
    else if (match(TokenType::KEYWORD, "object")) {
        auto declaration = parseObjectDeclaration(isExternal);
        declaration->isExternal = isExternal;
        node = std::move(declaration);
    }
	else if (match(TokenType::KEYWORD, "def")) {
        const bool isOperator = check(TokenType::KEYWORD, "operator");
		auto targetNode = parseFunctionDeclaration(isExternal);
        if (isOperator) validateGlobalOperator(*targetNode);
		targetNode->isExternal = isExternal;
		targetNode->isConstexpr = isConstexpr;
		if (isConstexpr) targetNode->mandatory = {marker.line, marker.column, marker.line, marker.column + 9};
		targetNode->isUnsafe = isUnsafeFunction;
		targetNode->isAsync = isAsyncFunction;
		node = std::move(targetNode);
	}
	else {
        if (isConstexpr) {
            const bool isMutable = advance().value == "var";
            auto varDecl = parseVariableDeclaration(isMutable);
            varDecl->isConstexpr = true;
            varDecl->mandatory = {marker.line, marker.column, marker.line, marker.column + 9};
            match(TokenType::OPERATOR, ";");
            return varDecl;
        }
		return parseStatement();
	}

	if (attributeNode) {
        auto* attrNode = attributeNode.get();
		attrNode->target = std::move(node);
		// `[@Intrinsic] external def name(...)` enables the compiler intrinsic `name` (see intrinsics.h).
		if (auto* function = dynamic_cast<FunctionDeclarationNode*>(attrNode->target.get())) {
			const ASTNode* attrExpr = attrNode->expr.get();
			const auto* attrIdent = dynamic_cast<const IdentifierNode*>(attrExpr);
			const auto* attrCall = dynamic_cast<const FunctionCallNode*>(attrExpr);
			if ((attrIdent && attrIdent->value == "Intrinsic") || (attrCall && attrCall->functionName == "Intrinsic")) {
				function->isIntrinsic = true;
				declaredIntrinsics().insert(function->name);
			}
		}
		return attributeNode;
	}

	return node;
}

std::unique_ptr<ASTNode> Parser::parseAnnotationExpression() {
    auto name = advance().value;
    if (!match(TokenType::OPERATOR, "(")) return std::make_unique<IdentifierNode>(name);
    auto call = std::make_unique<FunctionCallNode>();
    call->functionName = std::move(name);
    call->arguments = parseCallParameterList();
    return call;
}

std::unique_ptr<ClassBodyNode> Parser::parseClassBody() {
	auto classBody = std::make_unique<ClassBodyNode>();
	std::unordered_set<std::string> declaredTypes;
	while (!check(TokenType::OPERATOR, "}")) {
		if (isAtEnd()) {
			error("Unterminated class body");
			return nullptr;
		}
		if (atMacroCall()) {
			if (fragmentMode) {
				skipMacroCall();
			}
			else {
				expandMacroCall(false);
			}
			match(TokenType::OPERATOR, ";");
			continue;
		}

		if (match(TokenType::KEYWORD, "class") || match(TokenType::KEYWORD, "struct")) {
			const auto keyword = previous();
			if (!declaredTypes.insert(peek().value).second) {
				error("Duplicate nested type '" + peek().value + "'");
			}
			auto child = parseClassDeclaration();
			child->line = keyword.line;
			child->column = keyword.column;
			nestedDeclarations.push_back(std::move(child));
			match(TokenType::OPERATOR, ";");
		}
		else if (match(TokenType::KEYWORD, "override")) {
			expect(TokenType::KEYWORD, "def");
			auto method = parseFunctionDeclaration();
			method->isOverride = true;
			classBody->methods.push_back(std::move(method));
            match(TokenType::OPERATOR, ";");
		}
		else if (match(TokenType::KEYWORD, "def")) {
			classBody->methods.push_back(parseFunctionDeclaration());
            match(TokenType::OPERATOR, ";");
		}
		else if (match(TokenType::KEYWORD, "val") || match(TokenType::KEYWORD, "var")) {
			bool isMutable = previous().value == "var";
			auto field = parseVariableDeclaration(isMutable);
			field->isField = true;
			classBody->fields.push_back(std::move(field));
            match(TokenType::OPERATOR, ";");
		}
		else {
			error("Unexpected token in class body");
			advance();
		}
	}
	return classBody;
}

// One call argument. `name = value` is a named argument, matched to a parameter by name before
// type checking (default_arguments.cpp).
std::unique_ptr<ASTNode> Parser::parseCallArgument() {
    if (check(TokenType::IDENTIFIER) && peek(1).type == TokenType::OPERATOR && peek(1).value == "=") {
		auto named = std::make_unique<AssignmentExpressionNode>();
		named->line = peek().line;
		named->column = peek().column;
		named->left = std::make_unique<IdentifierNode>(advance().value);
		advance();  // '='
		named->right = parseExpression();
		named->isNamedArgument = true;
		return named;
	}
	return parseExpression();
}

std::vector<std::unique_ptr<ASTNode>> Parser::parseCallParameterList()
{
	std::vector<std::unique_ptr<ASTNode>> arguments;
	while (!check(TokenType::OPERATOR, ")")) {
		if (isAtEnd()) {
			error("Unterminated argument list");
			return std::vector<std::unique_ptr<ASTNode>>();
		}

		arguments.push_back(parseCallArgument());
		if (!match(TokenType::OPERATOR, ",")) {
			break;
		}
	}

	expect(TokenType::OPERATOR, ")");

	return arguments;
}

std::vector<std::unique_ptr<ParameterNode>> Parser::parseParameterList(bool constructor) {
	std::vector<std::unique_ptr<ParameterNode>> parameters;

	if (!check(TokenType::OPERATOR, ")")) {
		do {
			const bool mutableField = constructor && match(TokenType::KEYWORD, "var");
			if (constructor && !mutableField) match(TokenType::KEYWORD, "val");
			expect(TokenType::IDENTIFIER);
			std::string paramName = previous().value;

			const int paramLine = previous().line;
			const int paramColumn = previous().column;
			expect(TokenType::OPERATOR, ":");
			std::unique_ptr<Type> paramType = parseType();

			auto parameter = std::make_unique<ParameterNode>(paramName, paramType->clone());
			parameter->line = paramLine;
			parameter->column = paramColumn;
			parameter->isMutable = mutableField;
			if (match(TokenType::OPERATOR, "=")) {
				parameter->defaultValue = parseExpression();
			}
			parameters.push_back(std::move(parameter));
		} while (match(TokenType::OPERATOR, ","));
	}

	return parameters;
}

std::vector<std::unique_ptr<ASTNode>> Parser::parseArgumentList() {
	std::vector<std::unique_ptr<ASTNode>> arguments;
	if (!check(TokenType::OPERATOR, ")")) {
		do {
			arguments.push_back(parseCallArgument());
		} while (match(TokenType::OPERATOR, ","));
	}
	expect(TokenType::OPERATOR, ")");
	return arguments;
}

std::unique_ptr<ASTNode> Parser::parseLatexCommand() {
	auto latexParser = LatexMathEqParser(&tokens, &position);
	return latexParser.parse();
}

std::unique_ptr<ASTNode> Parser::parseInlineMathLatex() {
	auto latexParser = LatexMathEqParser(&tokens, &position);
	return latexParser.parse();
}

std::unique_ptr<ASTNode> Parser::parseBlockMathLatex() {
	auto latexParser = LatexMathEqParser(&tokens, &position);
	return latexParser.parse();
}
