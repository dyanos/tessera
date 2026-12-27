#include "parser.h"
#include "diagnostic_source.h"
#include "macro_expander.h"

#include <iostream>
#include <sstream>
#include <stdexcept>

bool Parser::isAtEnd() const {
	return position >= tokens.size() || tokens[position].type == TokenType::END_OF_FILE;
}

const Token& Parser::peek(int pos) const {
    const auto offset = pos < 0 ? 0u : static_cast<size_t>(pos);
    if (position < tokens.size() && offset < tokens.size() - position)
        return tokens[position + offset];
    if (!tokens.empty() && tokens.back().type == TokenType::END_OF_FILE)
        return tokens.back();
    static const Token end{TokenType::END_OF_FILE, "", 0, 0};
    return end;
}

const Token& Parser::advance() {
	if (!isAtEnd()) position++;
	return previous();
}

const Token& Parser::previous() const {
	if (position == 0) return tokens[0];
	return tokens[position - 1];
}

bool Parser::check(TokenType type, const std::string& value) const {
	if (isAtEnd()) return false;
	if (tokens[position].type != type) return false;
	if (!value.empty() && tokens[position].value != value &&
		!(type == TokenType::IDENTIFIER && macros::baseName(tokens[position].value) == value)) return false;
	return true;
}

bool Parser::match(TokenType type, const std::string& value) {
	while (position < tokens.size() && tokens[position].type == TokenType::COMMENT) {
		advance();
	}

	if (check(type, value)) {
		advance();
		return true;
	}
	return false;
}

bool Parser::checkWord(const std::string& value) const {
	if (isAtEnd()) return false;
	const Token& t = tokens[position];
	return (t.type == TokenType::IDENTIFIER || t.type == TokenType::KEYWORD) && macros::baseName(t.value) == value;
}

bool Parser::matchWord(const std::string& value) {
	while (position < tokens.size() && tokens[position].type == TokenType::COMMENT) {
		advance();
	}
	if (checkWord(value)) {
		advance();
		return true;
	}
	return false;
}

bool Parser::matchIdentifierName() {
	if (match(TokenType::IDENTIFIER)) {
		return true;
	}
	if (check(TokenType::KEYWORD, "box")) {
		advance();
		return true;
	}
	return false;
}

bool Parser::matchMemberName() {
	if (matchIdentifierName()) {
		return true;
	}
	// Keywords are fine as member names: a member is always reached through '.', so it cannot be
	// confused with the keyword's own syntax (`frame.filter(...)`, `xs.map(...)`).
	if (check(TokenType::KEYWORD)) {
		advance();
		return true;
	}
	return false;
}

bool Parser::saveTokenPosition() {
	positionStack.push_back(position);
	return true;
}

void Parser::restoreTokenPosition() {
	if (!positionStack.empty()) {
		position = positionStack.back();
		positionStack.pop_back();
	}
}

void Parser::discardTokenPosition() {
	if (!positionStack.empty()) {
		positionStack.pop_back();
	}
}

void Parser::expect(TokenType type, const std::string& value) {
	if (!check(type, value)) {
		std::string expected = value.empty() ? tokenTypeToString(type) : "'" + value + "'";
		std::string found = isAtEnd() ? "end of input" : "'" + peek().value + "'";
		error("Expected " + expected + ", but found " + found);
	}
	advance();
}

// Close a type-argument list. In nested generics (`Dict<String, Dict<String, Int>>`) the lexer reads
// the final `>>` as one shift operator; split it so each list consumes one '>'.
void Parser::expectClosingAngle() {
	if (check(TokenType::OPERATOR, ">>")) {
		Token second = tokens[position];
		second.value = ">";
		second.column += 1;
		tokens[position].value = ">";
		tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(position) + 1, second);
	}
	expect(TokenType::OPERATOR, ">");
}

void Parser::expectWord(const std::string& value) {
	if (!checkWord(value)) {
		std::string found = isAtEnd() ? "end of input" : "'" + peek().value + "'";
		error("Expected '" + value + "', but found " + found);
	}
	advance();
}

void Parser::error(const std::string& message) {
	std::ostringstream oss;
	oss << "Parser Error: " << message;
	if (!isAtEnd()) {
		if (sourceLocationOf(peek().line).line != peek().line && !quietErrors)
			oss << " (expanded source)";
		oss << " at line " << peek().line << ", column " << peek().column;
		oss << macros::expansionNote(peek().expansion);
	}
	if (!quietErrors) {
		if (!tokens.empty()) {
			const auto& token = peek();
			const auto [location, column, source] = diagnosticSource(token.line, token.column, isAtEnd());
			if (!location.file.empty()) {
				oss << "\n --> " << location.file << ":" << location.line << ":" << column;
				if (!source.empty()) oss << "\n" << source;
			}
		}
		std::cerr << oss.str() << std::endl;
	}
	throw SyntaxError(oss.str());
}

std::string Parser::tokenTypeToString(TokenType type) const {
	switch (type) {
	case TokenType::KEYWORD: return "keyword";
	case TokenType::IDENTIFIER: return "identifier";
    case TokenType::STRING_LITERAL: return "string literal";
    case TokenType::REGEX_LITERAL: return "regex literal";
	case TokenType::OPERATOR: return "operator";
	default: return "token";
	}
}
