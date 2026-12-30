#include "parser.h"
#include "macro_expander.h"
#include "all_ast.h"
#include "sugar.h"
#include "absolute_memory.h"

#include "integer_literal.h"
#include <charconv>
#include <cstdint>
#include <string>
#include <unordered_set>

namespace {
std::unique_ptr<ValueNode> intLiteral(int value) {
	return std::make_unique<ValueNode>(std::to_string(value), TokenType::INTEGER_LITERAL);
}

std::unique_ptr<ValueNode> doubleLiteral(double value) {
	return std::make_unique<ValueNode>(std::to_string(value), TokenType::FLOAT_LITERAL);
}
}

std::unique_ptr<ASTNode> Parser::parseLocated(std::unique_ptr<ASTNode> (Parser::*parseNode)()) {
	const int startLine = isAtEnd() ? 0 : peek().line;
	const int startColumn = isAtEnd() ? 0 : peek().column;
	auto node = (this->*parseNode)();
	if (node && !node->line) node->line = startLine;
	if (node && !node->column && node->line == startLine) node->column = startColumn;
	return node;
}

std::unique_ptr<ASTNode> Parser::parseStatement() {
	return parseLocated(&Parser::parseStatementWithoutLine);
}

void Parser::parseContractClauses(ASTNode& node, bool functionClauses, FunctionMetadata* metadata) {
	while (true) {
		parseContractClauseList(node, functionClauses);
		if (metadata && (checkWord("effects") || checkWord("cost") || checkWord("memory") || checkWord("parallelizable"))) {
			parseFunctionMetadata(*metadata);
			continue;
		}
		if (!match(TokenType::OPERATOR, "[%")) break;
		while (!isAtEnd() && !check(TokenType::OPERATOR, "%]")) {
			if (match(TokenType::OPERATOR, ";")) continue;
			if (functionClauses && match(TokenType::KEYWORD, "def")) {
				++specificationParseDepth;
				auto definition = parseFunctionDeclaration();
				--specificationParseDepth;
				definition->isSpecification = true;
				if (!node.contracts) node.contracts = std::make_shared<ContractClauses>();
				node.contracts->definitions.push_back(std::shared_ptr<ASTNode>(std::move(definition)));
				continue;
			}
			const size_t before = position;
			parseContractClauseList(node, functionClauses);
			if (position == before) {
				error(std::string("Expected ") + (functionClauses ? "'requires', 'ensures' or 'decreases'" : "'invariant' or 'decreases'") +
				      " in '[% ... %]', found '" + peek().value + "'");
				advance();
			}
		}
		expect(TokenType::OPERATOR, "%]");
	}
}

void Parser::parseFunctionMetadata(FunctionMetadata& metadata) {
	const size_t start = position;
	const auto word = macros::baseName(peek().value);
	const FunctionMetadata::Location location{peek().line, peek().column};
	auto fail = [&](const std::string& reason) {
		position = start;
		error(word + ": " + reason);
	};
	advance();
	if (word == "parallelizable") {
		if (metadata.parallelizable) fail("duplicate clause");
		if (check(TokenType::OPERATOR, "(")) fail("does not take arguments");
		metadata.parallelizable = location;
		return;
	}
	if (word == "effects") {
		if (metadata.effects) fail("duplicate clause");
		if (!match(TokenType::OPERATOR, "{")) fail("expected '{'");
		FunctionMetadata::Effects effects{location, {}};
		std::unordered_set<std::string> seen;
		if (!match(TokenType::OPERATOR, "}")) {
			do {
				if (!matchIdentifierName()) fail("expected effect name");
				auto name = macros::baseName(previous().value);
				if (!seen.insert(name).second) fail("duplicate effect '" + name + "'");
				effects.names.push_back(name);
			} while (match(TokenType::OPERATOR, ","));
			if (!match(TokenType::OPERATOR, "}")) fail("expected ',' or '}'");
		}
		metadata.effects = std::move(effects);
		return;
	}

	auto& field = word == "cost" ? metadata.cost : metadata.memory;
	if (field) fail("duplicate clause");
	if (!matchWord("O") || !match(TokenType::OPERATOR, "(")) fail("expected O(expression)");
	FunctionMetadata::Complexity expr{location, {peek().line, peek().column}, {}, {}};
	size_t depth = 0;
	while (true) {
		while (match(TokenType::OPERATOR, "(")) {
			++depth;
			expr.text += "(";
		}
		if (!(matchIdentifierName() || match(TokenType::INTEGER_LITERAL))) fail("expected name or unsigned integer");
		expr.text += macros::baseName(previous().value);
		while (depth && match(TokenType::OPERATOR, ")")) {
			--depth;
			expr.text += ")";
		}
		if (!match(TokenType::OPERATOR, "+") && !match(TokenType::OPERATOR, "*")) break;
		expr.text += " " + previous().value + " ";
	}
	if (depth || !match(TokenType::OPERATOR, ")")) fail("expected '+', '*' or ')'");
	expr.end = {previous().line, previous().column};
	field = std::move(expr);
}

void Parser::parseSpecificationDeclarations(std::vector<std::unique_ptr<ASTNode>>& out) {
	expect(TokenType::OPERATOR, "[%");
	while (!isAtEnd() && !check(TokenType::OPERATOR, "%]")) {
		if (match(TokenType::OPERATOR, ";")) continue;
		bool lemma = false;
		if (checkWord("lemma") && position + 1 < tokens.size() &&
		    (tokens[position + 1].type == TokenType::IDENTIFIER || tokens[position + 1].type == TokenType::KEYWORD)) {
			advance();
			lemma = true;
		}
		else if (!match(TokenType::KEYWORD, "def")) {
			error("Expected 'def' or 'lemma' in a top-level '[% ... %]', found '" + peek().value + "'");
			advance();
			continue;
		}
		++specificationParseDepth;
		auto function = parseFunctionDeclaration();
		--specificationParseDepth;
		function->isSpecification = true;
		function->isLemma = lemma;
		out.push_back(std::move(function));
	}
	expect(TokenType::OPERATOR, "%]");
}

std::unique_ptr<ASTNode> Parser::parseGhostBlock() {
	const int line = peek().line;
	expect(TokenType::OPERATOR, "[%");
	auto block = std::make_unique<BlockNode>();
	block->isSpecification = true;
	block->line = line;
	while (!isAtEnd() && !check(TokenType::OPERATOR, "%]")) {
		if (match(TokenType::OPERATOR, ";")) continue;
		++specificationParseDepth;
		auto statement = parseStatement();
		--specificationParseDepth;
		if (statement) block->statements.push_back(std::move(statement));
	}
	expect(TokenType::OPERATOR, "%]");
	return block;
}

void Parser::parseContractClauseList(ASTNode& node, bool functionClauses) {
	while (true) {
		std::string word;
		if (functionClauses && (checkWord("requires") || checkWord("ensures") || checkWord("decreases"))) word = peek().value;
		else if (!functionClauses && (checkWord("invariant") || checkWord("decreases"))) word = peek().value;
		else break;
		const int line = peek().line;
		advance();
		ContractClause clause;
		if ((check(TokenType::IDENTIFIER) || check(TokenType::KEYWORD)) && position + 1 < tokens.size() &&
		    tokens[position + 1].type == TokenType::OPERATOR && tokens[position + 1].value == ":") {
			clause.name = advance().value;
			advance();
		}
		const size_t first = position;
		// Not parseExpression(): in `def f(): Int requires x > 0 = body` the '=' starts the body.
		++specificationParseDepth;
		clause.expression = parsePipelineExpression();
		--specificationParseDepth;
		clause.line = line;
		const Token* before = nullptr;
		for (size_t i = first; i < position; ++i) {
			const Token& t = tokens[i];
			if (t.type == TokenType::COMMENT) continue;
			const bool closing = t.type == TokenType::OPERATOR && (t.value == ")" || t.value == "]" || t.value == ",");
			const bool opening = before && before->type == TokenType::OPERATOR && (before->value == "(" || before->value == "[");
			const bool call = before && t.type == TokenType::OPERATOR && (t.value == "(" || t.value == "[") &&
			                  (before->type == TokenType::IDENTIFIER || before->value == ")" || before->value == "]");
			if (before && !closing && !opening && !call) clause.text += " ";
			clause.text += t.type == TokenType::STRING_LITERAL ? "\"" + t.value + "\"" : t.value;
			before = &t;
		}
		if (!clause.name.empty()) clause.text = clause.name + ": " + clause.text;
		if (clause.expression) clause.expression->line = line;
		if (!node.contracts) node.contracts = std::make_shared<ContractClauses>();
		if (word == "requires") node.contracts->requiresClauses.push_back(std::move(clause));
		else if (word == "ensures") node.contracts->ensuresClauses.push_back(std::move(clause));
		else if (word == "invariant") node.contracts->invariants.push_back(std::move(clause));
		else node.contracts->decreases.push_back(std::move(clause));
	}
}

std::unique_ptr<ASTNode> Parser::parseStatementWithoutLine() {
	if (match(TokenType::OPERATOR, ";")) {
		return nullptr;
	}
	if (!fragmentMode && atMacroCall()) {
		while (atMacroCall()) {
			expandMacroCall(false);
		}
		while (match(TokenType::OPERATOR, ";")) {
		}
		if (isAtEnd() || check(TokenType::OPERATOR, "}")) {
			return nullptr;
		}
		return parseStatementWithoutLine();
	}
	if (check(TokenType::OPERATOR, "[%")) return parseGhostBlock();
	const auto marker = peek();
	bool isConstexpr = false;
	if (check(TokenType::KEYWORD, "constexpr") && peek(1).value != "(") {
		if (peek(1).value != "val" && peek(1).value != "var" && peek(1).value != "if")
			error("Expected a declaration or parenthesized expression after constexpr");
		isConstexpr = true;
		advance();
	}

	if (match(TokenType::KEYWORD, "unsafe")) {
        if (matchWord("access")) {
            if (!tessmem::compilation().enabled) error("unsafe access requires LLVM AOT compilation");
            tessmem::compilation().used = true;
            auto access = std::make_unique<tessmem::Access>();
            expect(TokenType::OPERATOR, "(");
            expect(TokenType::IDENTIFIER);
            access->name = previous().value;
            expect(TokenType::OPERATOR, ")");
            expect(TokenType::OPERATOR, "{");
            access->statements = std::move(parseBlock()->statements);
            access->isUnsafeContext = true;
            return access;
        }
		if (match(TokenType::KEYWORD, "def")) {
			auto functionNode = parseFunctionDeclaration();
			functionNode->isUnsafe = true;
			return functionNode;
		}
		expect(TokenType::OPERATOR, "{");
		auto block = parseBlock();
		block->isUnsafeContext = true;
		return block;
	}
	else if (match(TokenType::KEYWORD, "unatomic")) {
		expect(TokenType::OPERATOR, "{");
		auto block = parseBlock();
		block->isUnatomic = true;
		return block;
	}
	else if (match(TokenType::KEYWORD, "val") || match(TokenType::KEYWORD, "var")) {
		bool isMutable = previous().value == "var";
		if (looksLikeLetElse()) {
			return parseLetElse(isMutable);
		}
		auto expr = parseVariableDeclaration(isMutable);
		expr->isConstexpr = isConstexpr;
		if (isConstexpr) expr->mandatory = {marker.line, marker.column, marker.line, marker.column + 9};
		match(TokenType::OPERATOR, ";");
		return expr;
	}
	else if (match(TokenType::KEYWORD, "if")) {
		auto ifStmt = parseIfStatement();
		auto* ifNode = dynamic_cast<IfStatementNode*>(ifStmt.get());
		if (ifNode && isConstexpr) ifNode->isConstexpr = true;
		return ifStmt;
	}
	else if (match(TokenType::KEYWORD, "for")) {
		return parseForStatement();
	}
	else if (match(TokenType::KEYWORD, "def")) {
		return parseFunctionDeclaration();
	}
	else if (match(TokenType::KEYWORD, "return")) {
		std::unique_ptr<ASTNode> expr = nullptr;
		if (!isAtEnd() && !check(TokenType::OPERATOR, ";")) {
			expr = parseExpression();
				if (check(TokenType::OPERATOR, ",")) {
					auto tuple = std::make_unique<TupleExpressionNode>();
					tuple->elements.push_back(std::move(expr));
					while (match(TokenType::OPERATOR, ",")) {
						tuple->elements.push_back(parseExpression());
					}
					expr = std::move(tuple);
				}
		}
		match(TokenType::OPERATOR, ";");
		auto returnNode = std::make_unique<ReturnStatementNode>();
		returnNode->expression = std::move(expr);
		return returnNode;
	}
	else if (match(TokenType::KEYWORD, "break") || match(TokenType::KEYWORD, "continue")) {
		auto node = std::make_unique<LoopControlNode>(previous().value == "break");
		match(TokenType::OPERATOR, ";");
		return node;
	}
	else if (match(TokenType::KEYWORD, "while")) {
		return parseWhileStatement();
	}
	else if (match(TokenType::KEYWORD, "map")) {
		return parseMapStatement();
	}
	else if (match(TokenType::KEYWORD, "pmap")) {
		return parsePMapStatement();
	}
	else if (match(TokenType::KEYWORD, "reduce")) {
		return parseReduceStatement();
	}
	else if (match(TokenType::KEYWORD, "preduce")) {
		return parsePReduceStatement();
	}
	else if (match(TokenType::KEYWORD, "filter")) {
		return parseFilterStatement();
	}
	else if (match(TokenType::KEYWORD, "object")) {
		return parseObjectDeclaration();
	}
	else {
		if (check(TokenType::IDENTIFIER)) {
			saveTokenPosition();
			std::vector<DestructuringAssignmentNode::Target> targets;
			bool destructuring = false;
			advance();
			targets.push_back({ previous().value, false });
			if (check(TokenType::OPERATOR, ",")) {
				destructuring = true;
				while (match(TokenType::OPERATOR, ",")) {
					if (match(TokenType::IDENTIFIER)) {
						targets.push_back({ previous().value, false });
					} else { destructuring = false; break; }
				}
				if (destructuring && match(TokenType::OPERATOR, "=")) {
					auto rhs = parseExpression();
					match(TokenType::OPERATOR, ";");
					auto node = std::make_unique<DestructuringAssignmentNode>();
					node->targets = std::move(targets);
					node->value = std::move(rhs);
					discardTokenPosition();
					return node;
				}
			}
			restoreTokenPosition();
		}
		const auto start = position;
		auto expr = parseExpression();
		if (marker.type == TokenType::OPERATOR && (marker.value == "$" || marker.value == "$$") &&
		    previous().type == TokenType::OPERATOR && previous().value == ";") {
			auto* equality = dynamic_cast<BinaryExpressionNode*>(expr.get());
			if (equality && equality->op == "==" &&
			    (dynamic_cast<IdentifierNode*>(equality->left.get()) || dynamic_cast<ArrayAccessNode*>(equality->left.get()))) {
				size_t close = start + 1;
				while (close < position && tokens[close].value != marker.value) ++close;
				if (close + 2 == position)
					expr = std::make_unique<AssignmentExpressionNode>(std::move(equality->left), std::move(equality->right));
			}
		}
		match(TokenType::OPERATOR, ";");
		return expr;
	}
}

std::unique_ptr<ASTNode> Parser::parseMoleculeSimulationExpression() {
	if (match(TokenType::IDENTIFIER)) {
		// Optional model name.
	}
	expect(TokenType::OPERATOR, "{");

	int atomCount = 0;
	int bondCount = 0;
	auto addCount = [&](int& count, std::int64_t amount, const char* kind) {
		if (amount > INT32_MAX - count) error(std::string("Molecule ") + kind + " count exceeds Int range");
		count += static_cast<int>(amount);
	};
	auto dimension = [&](const char* name) -> std::int64_t {
		const auto& token = peek();
		if (token.type != TokenType::INTEGER_LITERAL && token.type != TokenType::HEX_LITERAL &&
		    token.type != TokenType::BINARY_LITERAL && token.type != TokenType::OCTAL_LITERAL)
			error(std::string("Expected lattice ") + name);
		const IntegerLiteral literal(token.type, token.value);
		const int base = literal.base ? literal.base : (literal.digits[0] == '0' ? 8 : 10);
		const char* end = token.value.c_str() + token.value.size();
		std::int32_t value = 0;
		const auto parsed = std::from_chars(literal.digits, end, value, base);
		if (parsed.ec != std::errc{} || parsed.ptr != end || value < 0)
			error(std::string("Lattice ") + name + " out of Int range");
		advance();
		return value;
	};
	std::unique_ptr<ASTNode> steps = intLiteral(100);
	std::unique_ptr<ASTNode> dt = doubleLiteral(0.001);
	std::unique_ptr<ASTNode> temperature = doubleLiteral(300.0);

	while (!check(TokenType::OPERATOR, "}")) {
		if (isAtEnd()) {
			error("Unterminated molecule simulation block");
			return nullptr;
		}

		if (matchWord("atom")) {
			if (!checkWord("at") && (match(TokenType::IDENTIFIER) || match(TokenType::KEYWORD))) {
				// Optional atom label or element symbol.
			}
			if (matchWord("at")) {
				expect(TokenType::OPERATOR, "(");
				parseExpression();
				expect(TokenType::OPERATOR, ",");
				parseExpression();
				expect(TokenType::OPERATOR, ",");
				parseExpression();
				expect(TokenType::OPERATOR, ")");
			}
			addCount(atomCount, 1, "atom");
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("lattice")) {
			const auto width = dimension("width");
			expect(TokenType::IDENTIFIER, "x");
			const auto height = dimension("height");
			addCount(atomCount, width * height, "atom");
			addCount(bondCount, (width > 1 ? (width - 1) * height : 0) +
			                    (height > 1 ? width * (height - 1) : 0), "bond");
			if (matchWord("spacing")) {
				parsePrimaryExpression();
			}
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("bond")) {
			parseExpression();
			if (match(TokenType::OPERATOR, ",")) {
				parseExpression();
			}
			else {
				parseExpression();
			}
			addCount(bondCount, 1, "bond");
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("steps")) {
			steps = parseExpression();
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("dt")) {
			dt = parseExpression();
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("temperature")) {
			temperature = parseExpression();
			match(TokenType::OPERATOR, ";");
		}
		else {
			error("Expected atom, bond, steps, dt, or temperature in molecule block");
			advance();
		}
	}
	expect(TokenType::OPERATOR, "}");

	auto callNode = std::make_unique<FunctionCallNode>();
	callNode->functionName = "mdSimulate";
	callNode->arguments.push_back(intLiteral(atomCount));
	callNode->arguments.push_back(intLiteral(bondCount));
	callNode->arguments.push_back(std::move(steps));
	callNode->arguments.push_back(std::move(dt));
	callNode->arguments.push_back(std::move(temperature));
	return callNode;
}

std::unique_ptr<ASTNode> Parser::parseCfdSimulationExpression() {
	if (match(TokenType::IDENTIFIER)) {
		// Optional case name.
	}
	expect(TokenType::OPERATOR, "{");

	std::unique_ptr<ASTNode> width = intLiteral(32);
	std::unique_ptr<ASTNode> height = intLiteral(32);
	std::unique_ptr<ASTNode> steps = intLiteral(100);
	std::unique_ptr<ASTNode> dt = doubleLiteral(0.01);
	std::unique_ptr<ASTNode> viscosity = doubleLiteral(0.001);
	std::unique_ptr<ASTNode> velocity = doubleLiteral(1.0);

	while (!check(TokenType::OPERATOR, "}")) {
		if (isAtEnd()) {
			error("Unterminated cfd simulation block");
			return nullptr;
		}

		if (matchWord("grid")) {
			width = parseExpression();
			if (match(TokenType::IDENTIFIER, "x") || match(TokenType::OPERATOR, ",")) {
				height = parseExpression();
			}
			else {
				error("Expected 'x' or ',' in cfd grid declaration");
			}
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("steps")) {
			steps = parseExpression();
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("dt")) {
			dt = parseExpression();
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("viscosity")) {
			viscosity = parseExpression();
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("velocity")) {
			velocity = parseExpression();
			match(TokenType::OPERATOR, ";");
		}
		else {
			error("Expected grid, steps, dt, viscosity, or velocity in cfd block");
			advance();
		}
	}
	expect(TokenType::OPERATOR, "}");

	auto callNode = std::make_unique<FunctionCallNode>();
	callNode->functionName = "cfdSimulate";
	callNode->arguments.push_back(std::move(width));
	callNode->arguments.push_back(std::move(height));
	callNode->arguments.push_back(std::move(steps));
	callNode->arguments.push_back(std::move(dt));
	callNode->arguments.push_back(std::move(viscosity));
	callNode->arguments.push_back(std::move(velocity));
	return callNode;
}

std::unique_ptr<ASTNode> Parser::parseProteinMcmcExpression() {
	if (match(TokenType::IDENTIFIER)) {
		// Optional model name.
	}
	expect(TokenType::OPERATOR, "{");

	int residueCount = 0;
	std::unique_ptr<ASTNode> steps = intLiteral(1000);
	std::unique_ptr<ASTNode> temperature = doubleLiteral(300.0);

	while (!check(TokenType::OPERATOR, "}")) {
		if (isAtEnd()) {
			error("Unterminated protein MCMC block");
			return nullptr;
		}

		if (matchWord("chain")) {
			if (match(TokenType::STRING_LITERAL)) {
				residueCount += static_cast<int>(previous().value.size());
			}
			else {
				error("Expected protein chain string literal");
			}
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("mcmc")) {
			expectWord("steps");
			steps = parsePrimaryExpression();
			match(TokenType::OPERATOR, ";");
		}
		else if (matchWord("temperature")) {
			temperature = parsePrimaryExpression();
			match(TokenType::OPERATOR, ";");
		}
		else {
			error("Expected chain, mcmc, or temperature in protein block");
			advance();
		}
	}
	expect(TokenType::OPERATOR, "}");

	auto callNode = std::make_unique<FunctionCallNode>();
	callNode->functionName = "proteinMcmc";
	callNode->arguments.push_back(intLiteral(residueCount));
	callNode->arguments.push_back(std::move(steps));
	callNode->arguments.push_back(std::move(temperature));
	return callNode;
}

std::unique_ptr<ASTNode> Parser::parseOdeSimulationExpression() {
	if (!matchWord("euler")) {
		error("Expected ODE solver name 'euler'");
	}

	std::unique_ptr<ASTNode> differentialFunction;
	if (match(TokenType::IDENTIFIER) || match(TokenType::KEYWORD)) {
		differentialFunction = std::make_unique<IdentifierNode>(previous().value);
	}
	else {
		error("Expected differential function name after 'ode euler'");
		differentialFunction = std::make_unique<IdentifierNode>("unknown");
	}

	expectWord("from");
	expect(TokenType::OPERATOR, "(");
	auto t0 = parsePrimaryExpression();
	expect(TokenType::OPERATOR, ",");
	auto y0 = parsePrimaryExpression();
	expect(TokenType::OPERATOR, ")");

	expectWord("step");
	auto h = parsePrimaryExpression();

	expectWord("steps");
	auto n = parsePrimaryExpression();

	auto callNode = std::make_unique<FunctionCallNode>();
	callNode->functionName = "odeEuler";
	callNode->arguments.push_back(std::move(differentialFunction));
	callNode->arguments.push_back(std::move(t0));
	callNode->arguments.push_back(std::move(y0));
	callNode->arguments.push_back(std::move(h));
	callNode->arguments.push_back(std::move(n));
	return callNode;
}

std::unique_ptr<BlockNode> Parser::parseBlock() {
	auto block = std::make_unique<BlockNode>();
	const Token openingBrace = previous();
	while (!match(TokenType::OPERATOR, "}")) {
		if (isAtEnd()) {
			error("Unterminated block opened at line " + std::to_string(openingBrace.line) +
				", column " + std::to_string(openingBrace.column));
			return nullptr;
		}
		auto stmt = parseNextStatement(false);
		if (stmt) {
			block->statements.push_back(std::move(stmt));
		}
	}
	nestLetElse(block->statements);
	return block;
}

std::unique_ptr<ASTNode> Parser::parseIfStatement() {
	auto ifNode = std::make_unique<IfStatementNode>();

	// Handle "if constexpr (...)" syntax
	if (match(TokenType::KEYWORD, "constexpr")) {
		ifNode->isConstexpr = true;
	}

	expect(TokenType::OPERATOR, "(");
	ifNode->condition = parseExpression();
	expect(TokenType::OPERATOR, ")");

	if (match(TokenType::OPERATOR, "{")) {
		ifNode->thenBlock = parseBlock();
	}
	else {
		error("Expected '{' after 'if' condition");
	}

	if (match(TokenType::KEYWORD, "else")) {
		if (match(TokenType::OPERATOR, "{")) {
			ifNode->elseBlock = parseBlock();
		}
		else if (match(TokenType::KEYWORD, "if")) {
			auto elseIfBlock = std::make_unique<BlockNode>();
			elseIfBlock->statements.push_back(parseIfStatement());
			ifNode->elseBlock = std::move(elseIfBlock);
		}
		else {
			error("Expected '{' or 'if' after 'else'");
		}
	}

	if (!ifNode->isConstexpr && conditionHasPatternTest(ifNode->condition.get())) {
		return lowerPatternIf(std::move(ifNode));
	}
	return ifNode;
}

std::unique_ptr<ASTNode> Parser::parseForStatement() {
	auto forNode = std::make_unique<ForStatementNode>();

	expect(TokenType::OPERATOR, "(");

	if (match(TokenType::IDENTIFIER)) {
		forNode->variable = previous().value;
		if (match(TokenType::OPERATOR, ",")) {
			forNode->tokenValue = forNode->variable;
			expect(TokenType::IDENTIFIER);
			forNode->variable = previous().value;
		}

		if (match(TokenType::OPERATOR, "<-")) {
			// Token-stream iteration sugar.  It preserves the ordinary range-loop
			// representation so existing loop lowering remains the single backend.
			if (check(TokenType::IDENTIFIER) && peek(1).type == TokenType::OPERATOR && peek(1).value == "." &&
				peek(2).type == TokenType::IDENTIFIER && macros::baseName(peek(2).value) == "between") {
				advance();
				forNode->tokenStream = std::make_unique<IdentifierNode>(previous().value);
				expect(TokenType::OPERATOR, ".");
				expect(TokenType::IDENTIFIER, "between");
				expect(TokenType::OPERATOR, "(");
				auto startExpr = parseExpression();
				expect(TokenType::OPERATOR, ",");
				auto endExpr = parseExpression();
				expect(TokenType::OPERATOR, ")");
				if (match(TokenType::OPERATOR, ".")) {
					expect(TokenType::IDENTIFIER, "withoutTrivia");
					expect(TokenType::OPERATOR, "(");
					expect(TokenType::OPERATOR, ")");
					forNode->skipTrivia = true;
				}
				if (forNode->tokenValue.empty()) {
					error("Token iteration requires both text and ordinal names");
				}
				forNode->isRange = true;
				forNode->isInclusive = false;
				auto rangeExpr = std::make_unique<RangeExpressionNode>();
				rangeExpr->startExpr = std::move(startExpr);
				rangeExpr->endExpr = std::move(endExpr);
				rangeExpr->isInclusive = false;
				forNode->iterableExpr = std::move(rangeExpr);
			}
			else {
			auto startExpr = parseExpression();

			if (match(TokenType::KEYWORD, "to") || match(TokenType::KEYWORD, "until")) {
				forNode->isRange = true;
				forNode->isInclusive = macros::baseName(previous().value) == "to";

				auto endExpr = parseExpression();

				auto rangeExpr = std::make_unique<RangeExpressionNode>();
				rangeExpr->startExpr = std::move(startExpr);
				rangeExpr->endExpr = std::move(endExpr);
				rangeExpr->isInclusive = forNode->isInclusive;

				forNode->iterableExpr = std::move(rangeExpr);
			}
			else {
				forNode->iterableExpr = std::move(startExpr);
			}
			}
		}
		else {
			error("Expected '<-' in for comprehension");
		}
	}
	else {
		error("Expected identifier in for comprehension");
	}

	expect(TokenType::OPERATOR, ")");
	parseContractClauses(*forNode, false);

	if (match(TokenType::OPERATOR, "{")) {
		forNode->body = parseBlock();
	}
	else {
		error("Expected '{' after 'for' comprehension");
	}

	return forNode;
}

std::unique_ptr<ASTNode> Parser::parseWhileStatement() {
	auto whileNode = std::make_unique<WhileStatementNode>();

	expect(TokenType::OPERATOR, "(");
	whileNode->condition = parseExpression();
	expect(TokenType::OPERATOR, ")");
	parseContractClauses(*whileNode, false);

	if (match(TokenType::OPERATOR, "{")) {
		whileNode->body = parseBlock();
	}
	else {
		error("Expected '{' after 'while' condition");
	}

	return whileNode;
}

std::unique_ptr<ASTNode> Parser::parseMapStatement() {
	auto mapNode = std::make_unique<MapStatementNode>();

	expect(TokenType::OPERATOR, "(");

	if (match(TokenType::IDENTIFIER)) {
		mapNode->variable = previous().value;

		if (match(TokenType::OPERATOR, "<-")) {
			mapNode->iterableExpr = parseExpression();
		}
		else {
			error("Expected '<-' in map statement");
		}
	}
	else {
		error("Expected identifier in map statement");
	}

	expect(TokenType::OPERATOR, ")");

	if (match(TokenType::OPERATOR, "{")) {
		mapNode->body = parseBlock();
	}
	else {
		error("Expected '{' after 'map' statement");
	}

	return mapNode;
}

std::unique_ptr<ASTNode> Parser::parsePMapStatement() {
	auto pmapNode = std::make_unique<PMapStatementNode>();

	expect(TokenType::OPERATOR, "(");

    if ((check(TokenType::IDENTIFIER) || check(TokenType::KEYWORD)) &&
        peek(1).type == TokenType::OPERATOR && peek(1).value == ",") {
        pmapNode->backend = advance().value;
        expect(TokenType::OPERATOR, ",");
    }

	if (match(TokenType::IDENTIFIER)) {
		pmapNode->variable = previous().value;

		if (match(TokenType::OPERATOR, "<-")) {
			pmapNode->iterableExpr = parseExpression();
		}
		else {
			error("Expected '<-' in pmap statement");
		}
	}
	else {
		error("Expected identifier in pmap statement");
	}

	expect(TokenType::OPERATOR, ")");

	if (match(TokenType::OPERATOR, "{")) {
		pmapNode->body = parseBlock();
	}
	else {
		error("Expected '{' after 'pmap' statement");
	}

	return pmapNode;
}

std::unique_ptr<ASTNode> Parser::parseReduceStatement() {
	auto reduceNode = std::make_unique<ReduceStatementNode>();

	expect(TokenType::OPERATOR, "(");

	if (match(TokenType::IDENTIFIER)) {
		reduceNode->variable = previous().value;

		if (match(TokenType::OPERATOR, "<-")) {
			reduceNode->iterableExpr = parseExpression();
		}
		else {
			error("Expected '<-' in reduce statement");
		}
	}
	else {
		error("Expected identifier in reduce statement");
	}

	// Parse required initial value: reduce(x <- arr, initVal) { body }
	if (!match(TokenType::OPERATOR, ",")) {
		error("Expected ',' and initial value in reduce statement");
	}
	reduceNode->initialValue = parseExpression();

	expect(TokenType::OPERATOR, ")");

	if (match(TokenType::OPERATOR, "{")) {
		reduceNode->body = parseBlock();
	}
	else {
		error("Expected '{' after 'reduce' statement");
	}

	return reduceNode;
}

std::unique_ptr<ASTNode> Parser::parsePReduceStatement() {
	auto reduceNode = std::make_unique<ReduceStatementNode>();
	reduceNode->isParallel = true;

	expect(TokenType::OPERATOR, "(");

	if (match(TokenType::IDENTIFIER) || match(TokenType::KEYWORD)) {
		reduceNode->backend = previous().value;
	}
	else {
		error("Expected backend policy in preduce statement");
	}
	expect(TokenType::OPERATOR, ",");

	if (match(TokenType::IDENTIFIER)) {
		reduceNode->accumulatorVariable = previous().value;
	}
	else {
		error("Expected accumulator identifier in preduce statement");
	}
	expect(TokenType::OPERATOR, ",");

	if (match(TokenType::IDENTIFIER)) {
		reduceNode->variable = previous().value;

		if (match(TokenType::OPERATOR, "<-")) {
			reduceNode->iterableExpr = parseExpression();
		}
		else {
			error("Expected '<-' in preduce statement");
		}
	}
	else {
		error("Expected element identifier in preduce statement");
	}

	if (!match(TokenType::OPERATOR, ",")) {
		error("Expected ',' and initial value in preduce statement");
	}
	reduceNode->initialValue = parseExpression();

	expect(TokenType::OPERATOR, ")");

	if (match(TokenType::OPERATOR, "{")) {
		reduceNode->body = parseBlock();
	}
	else {
		error("Expected '{' after 'preduce' statement");
	}

	return reduceNode;
}

std::unique_ptr<ASTNode> Parser::parseFilterStatement() {
	auto filterNode = std::make_unique<FilterStatementNode>();

	expect(TokenType::OPERATOR, "(");

	if (match(TokenType::IDENTIFIER)) {
		filterNode->variable = previous().value;

		if (match(TokenType::OPERATOR, "<-")) {
			filterNode->iterableExpr = parseExpression();
		}
		else {
			error("Expected '<-' in filter statement");
		}
	}
	else {
		error("Expected identifier in filter statement");
	}

	expect(TokenType::OPERATOR, ")");

	if (match(TokenType::OPERATOR, "{")) {
		filterNode->body = parseBlock();
	}
	else {
		error("Expected '{' after 'filter' statement");
	}

	return filterNode;
}
