#include "compiler_session.h"
#include "LatexMathEqParser.h"
#include "integer_literal.h"

#include "BinaryExpressionNode.h"
#include "FunctionCallNode.h"
#include "PrefixExpressionNode.h"
#include "IdentifierNode.h"
#include "ForStatementNode.h"
#include "ForallStatementNode.h"
#include "IfStatementNode.h"
#include "ValueNode.h"
#include "UnitNode.h"
#include "UnaryExpressionNode.h"
#include "RangeExpressionNode.h"
#include "ArrayLiteralNode.h"
#include "ArrayAccessNode.h"
#include "AssignmentExpressionNode.h"
#include "BlockNode.h"
#include "VariableDeclarationNode.h"
#include "LambdaExpressionNode.h"
#include "ParameterNode.h"
#include "ReturnStatementNode.h"

#include <charconv>
#include <iostream>

namespace {
std::unique_ptr<BinaryExpressionNode> mathBinary(std::unique_ptr<ASTNode> left, const std::string& op,
                                                 std::unique_ptr<ASTNode> right) {
	auto node = std::make_unique<BinaryExpressionNode>(std::move(left), op, std::move(right));
	node->latexArithmetic = op == "+" || op == "-" || op == "*" || op == "/" || op == "implicit*";
	return node;
}

std::unique_ptr<ASTNode> mathReduction(const std::string& name, const std::string& axis, std::unique_ptr<ASTNode> arg) {
	auto reduce = [&](const std::string& fn, std::unique_ptr<ASTNode> value) {
		auto call = std::make_unique<FunctionCallNode>();
		call->functionName = fn;
		call->arguments.push_back(std::move(value));
		call->arguments.push_back(std::make_unique<ValueNode>(axis, TokenType::INTEGER_LITERAL));
		return call;
	};
	if (name != "softmax") return reduce(name, std::move(arg));
	if (axis != "1") throw std::runtime_error("Only row-wise \\softmax_1 is supported.");
	auto block = std::make_unique<BlockNode>();
	auto bind = [&](const std::string& id, std::unique_ptr<ASTNode> expr) {
		block->statements.push_back(std::make_unique<VariableDeclarationNode>(id, nullptr, std::move(expr)));
	};
	auto ref = [](const std::string& id) { return std::make_unique<IdentifierNode>(id); };
	std::string input = "$scores";
	if (arg->nodeType == ASTNodeType::IDENTIFIER) input = static_cast<IdentifierNode*>(arg.get())->value;
	else bind(input, std::move(arg));
	bind("$peak", reduce("max", ref(input)));
	auto ex = std::make_unique<FunctionCallNode>();
	ex->functionName = "exp";
	ex->arguments.push_back(mathBinary(ref(input), "-", ref("$peak")));
	bind("$ex", std::move(ex));
	bind("$total", reduce("sum", ref("$ex")));
	block->statements.push_back(mathBinary(ref("$ex"), "/", ref("$total")));
	return block;
}
}

std::unique_ptr<ASTNode> LatexMathEqParser::parse() {
	if (isAtEnd()) {
		throw std::runtime_error("Unexpected end of input while parsing LaTeX expression.");
	}

	const auto delimiter = previous().value;
	auto expression = parseExpr();
	if ((delimiter == "$" || delimiter == "$$") && !check(TokenType::OPERATOR, delimiter)) {
		throw std::runtime_error("Expected '" + delimiter + "' to close LaTeX expression.");
	}
	return expression;
}

bool LatexMathEqParser::isAtEnd() const {
	return *position >= tokens->size() || (*tokens)[*position].type == TokenType::END_OF_FILE;
}

const Token& LatexMathEqParser::peek(int pos) const {
	if (pos < 0)
		return (*tokens)[*position];
	else if (*position + static_cast<size_t>(pos) < tokens->size())
		return (*tokens)[*position + pos];
	else {
		return (*tokens)[tokens->size() - 1];
	}
}

const Token& LatexMathEqParser::advance() {
	if (!isAtEnd()) (*position)++;
	return previous();
}

const Token& LatexMathEqParser::previous() const {
	if (*position == 0) return (*tokens)[0];
	return (*tokens)[*position - 1];
}

bool LatexMathEqParser::check(TokenType type, const std::string& value) const {
	if (isAtEnd()) return false;
	if (type == TokenType::OPERATOR && value == "_" && peek().type == TokenType::IDENTIFIER) return peek().value == "_";
	if ((*tokens)[*position].type != type) return false;
	if (!value.empty() && (*tokens)[*position].value != value) return false;
	return true;
}

bool LatexMathEqParser::match(TokenType type, const std::string& value) {
	while (!isAtEnd() && (*tokens)[*position].type == TokenType::COMMENT) {
		advance();
	}

	if (check(type, value)) {
		advance();
		return true;
	}

	return false;
}

// ===== Operator Symbol Tables =====
const char* operatorSymbolTable[] = {
	"+", "-", "*", "/", "^",
	"=", "<", ">", "<=", ">=", "!=",
	"times", "div", "pm", "mp",
	"cdot", "leq", "geq", "neq"
};

// ===== Constant Symbol Tables =====
const char* constantSymbolTable[] = {
	"pi", "e", "i", "phi", "gamma", "inf"
};

// ===== Greek Letter Symbol Tables =====
const char* greekLetterSymbolTable[] = {
	"alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta",
	"iota", "kappa", "lambda", "mu", "nu", "xi", "omicron", "pi",
	"rho", "sigma", "tau", "upsilon", "phi", "chi", "psi", "omega",
	"Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta", "Eta", "Theta",
	"Iota", "Kappa", "Lambda", "Mu", "Nu", "Xi", "Omicron", "Pi",
	"Rho", "Sigma", "Tau", "Upsilon", "Phi", "Chi", "Psi", "Omega"
};

// ===== Aggregate Function Symbol Tables =====
const char* aggregateFunctionSymbolTable[] = {
	"sum", "int", "biguplus", "bigoplus", "bigvee", "prod", "oint", "bigcap", "bigotimes", "bigwedge", "coprod", "iint", "bigcup", "bigodot", "bigsqcup"
};

// ===== Function No-Arg Symbol Tables =====
const char* functionNoArgSymbolTable[] = {
	"inf", "NaN", "emptyset", "infty"
};

// ===== Function One-Arg Symbol Tables =====
const char* functionOneArgSymbolTable[] = {
	"arccos", "arcsin", "arctan", "arg",
	"cos", "cosh", "cot", "coth",
	"csc", "deg", "det", "dim",
	"exp", "gcd", "hom",
	"ker", "lg", "lim", "liminf",
	"limsup", "ln", "log", "max",
	"min", "Pr", "sec", "sin",
	"sinh", "sup", "tan", "tanh",
	"sqrt", "overline", "overrightarrow", "underline", "overleftarrow", "widehat", "overbrace", "widetilde", "underbrace"
};

// ===== Function Two-Arg Symbol Tables =====
const char* functionTwoArgSymbolTable[] = {
	"arctan2", "binom", "gcd", "lg", "log", "max", "min", "pow", "frac"
};

// ===== Relational Operators (관계 연산자) =====
// https://www.cmor-faculty.rice.edu/~heinken/latex/symbols.pdf 참고
const char* relationalOperatorSymbolTable[] = {
	"=", "<", ">", "leq", "geq", "neq",
	"approx", "sim", "simeq", "equiv", "cong",
	"ll", "gg", "doteq", "asymp", "propto",
	"perp", "parallel", "models", "mid", "vert"
};

// ===== Binary Operators (이항 연산자) =====
const char* binaryOperatorSymbolTable[] = {
	"+", "-", "*", "/", "^",
	"times", "div", "pm", "mp", "cdot",
	"ast", "star", "cap", "cup", "subseteq",
	"subset", "supseteq", "supset", "in", "notin",
	"bigcap", "bigcup", "circ", "bullet", "oplus",
	"ominus", "otimes", "oslash", "odot", "vee",
	"wedge", "setminus", "backslash", "wr", "sqcap",
	"sqcup", "triangleleft", "triangleright", "lhd", "rhd"
};

// ===== Arrows (화살표) =====
const char* arrowSymbolTable[] = {
	"rightarrow", "leftarrow", "leftrightarrow",
	"Rightarrow", "Leftarrow", "Leftrightarrow",
	"to", "gets", "mapsto", "longmapsto",
	"updownarrow", "Updownarrow", "uparrow", "downarrow",
	"nrightarrow", "nleftarrow", "dashrightarrow", "dashleftarrow",
	"leftharpoonup", "leftharpoondown", "rightharpoonup", "rightharpoondown",
	"leftrightharpoons", "rightleftharpoons", "nearrow", "searrow",
	"swarrow", "nwarrow", "Rrightarrow", "Lleftarrow"
};

// ===== Miscellaneous Symbols (기타 심볼) =====
const char* miscSymbolSymbolTable[] = {
	"infty", "emptyset", "varnothing", "partial", "nabla",
	"hbar", "ell", "imath", "jmath", "Re", "Im",
	"wp", "Bbbk", "oslash", "mho", "dagger", "ddagger",
	"heartsuit", "diamondsuit", "clubsuit", "spadesuit", "sharp",
	"flat", "natural", "smile", "frown", "wr",
	"dag", "ddag", "lozenge", "circledS", "top", "bot",
	"prime", "forall", "exists", "neg", "vert", "Vert",
	"angle", "therefore", "because", "checkmark", "square"
};

// ===== Logical Operators (논리 연산자) =====
const char* logicalOperatorSymbolTable[] = {
	"wedge", "vee", "neg", "forall", "exists",
	"therefore", "because", "Rightarrow", "Leftarrow",
	"Leftrightarrow"
};

// ===== Calligraphic Fonts (캘리그래피 폰트) =====
const char* calligraphicFontSymbolTable[] = {
	"mathcal", "mathbf", "mathit", "mathtt",
	"mathsf", "mathfrak", "mathbb", "mathscr",
	"textit", "textbf", "texttt", "textsf"
};

// ===== 행렬 환경 (Matrix Environments) =====
const char* matrixEnvironmentTable[] = {
	"matrix", "pmatrix", "bmatrix", "vmatrix", "Bmatrix", "Vmatrix",
	"smallmatrix"
};

// ===== LaTeX 명령어 미리보기 =====
// 현재 위치가 '\' + IDENTIFIER 형태인지 확인하고, 명령어 이름을 반환
std::string LatexMathEqParser::tryPeekLatexCommand() const {
	if (*position < tokens->size() &&
		(*tokens)[*position].type == TokenType::OPERATOR &&
		(*tokens)[*position].value == "\\" &&
		*position + 1 < tokens->size() &&
		(*tokens)[*position + 1].type == TokenType::IDENTIFIER) {
		return (*tokens)[*position + 1].value;
	}
	return "";
}

// ===== 연산자 우선순위 기반 파싱 =====
//
// 우선순위 (낮음 → 높음):
//   parseExpr        : 최상위 진입점
//   parseRelational  : =, <, >, <=, >=, !=, \leq, \geq, \neq, ...
//   parseAdditive    : +, -, \pm, \mp
//   parseMultiplicative : *, /, \times, \div, \cdot
//   parsePostfix     : ^(거듭제곱), _(첨자)
//   parseSimpleExpr  : 단항 연산자, 괄호, 중괄호
//   parseTerminal    : 숫자, 식별자, \명령어

std::unique_ptr<ASTNode> LatexMathEqParser::parseExpr() {
	return parseRelational();
}

// ===== 관계 연산자: =, <, >, <=, >=, !=, \leq, \geq, \neq 등 =====
std::unique_ptr<ASTNode> LatexMathEqParser::parseRelational() {
	auto left = parseAdditive();

	while (true) {
		if (isAtEnd() || check(TokenType::OPERATOR, "$") || check(TokenType::OPERATOR, "$$") ||
			check(TokenType::OPERATOR, ")") || check(TokenType::OPERATOR, "}") ||
			check(TokenType::OPERATOR, "&")) {
			break;
		}
		// 행 구분자 \\ 또는 \end 확인
		{
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "end") break;
			if (check(TokenType::OPERATOR, "\\") && *position + 1 < tokens->size() &&
				(*tokens)[*position + 1].type == TokenType::OPERATOR && (*tokens)[*position + 1].value == "\\") {
				break;
			}
		}

		std::string op;

		// 단일 토큰 관계 연산자
		if (check(TokenType::OPERATOR, "=") || check(TokenType::OPERATOR, "<") ||
			check(TokenType::OPERATOR, ">") || check(TokenType::OPERATOR, "<=") ||
			check(TokenType::OPERATOR, ">=") || check(TokenType::OPERATOR, "!=")) {
			op = advance().value;
			if (op == "=") op = "==";
		}
		// LaTeX 명령어 관계 연산자 (\leq, \geq, \neq, \approx 등)
		else {
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "leq" || cmd == "geq" || cmd == "neq" ||
				cmd == "approx" || cmd == "sim" || cmd == "simeq" ||
				cmd == "equiv" || cmd == "cong" || cmd == "ll" || cmd == "gg" ||
				cmd == "doteq" || cmd == "asymp" || cmd == "propto") {
				advance(); // consume '\'
				advance();
				if (cmd == "leq") op = "<=";
				else if (cmd == "geq") op = ">=";
				else if (cmd == "neq") op = "!=";
				else throw std::runtime_error("\\" + cmd + " is not supported in formulas yet.");
			}
			else {
				break;
			}
		}

		auto right = parseAdditive();
		left = std::make_unique<BinaryExpressionNode>(std::move(left), op, std::move(right));
	}

	return left;
}

// ===== 덧셈/뺄셈: +, -, \pm, \mp =====
std::unique_ptr<ASTNode> LatexMathEqParser::parseAdditive() {
	auto left = parseMultiplicative();

	while (true) {
		if (isAtEnd() || check(TokenType::OPERATOR, "$") || check(TokenType::OPERATOR, "$$") ||
			check(TokenType::OPERATOR, ")") || check(TokenType::OPERATOR, "}") ||
			check(TokenType::OPERATOR, "&")) {
			break;
		}
		// 행 구분자 \\ 또는 \end 확인
		{
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "end") break;
			if (check(TokenType::OPERATOR, "\\") && *position + 1 < tokens->size() &&
				(*tokens)[*position + 1].type == TokenType::OPERATOR && (*tokens)[*position + 1].value == "\\") {
				break;
			}
		}

		std::string op;

		if (check(TokenType::OPERATOR, "+") || check(TokenType::OPERATOR, "-")) {
			op = advance().value;
		}
		else {
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "pm" || cmd == "mp") {
				advance(); // consume '\'
				op = advance().value;
			}
			else {
				break;
			}
		}

		auto right = parseMultiplicative();
		left = mathBinary(std::move(left), op, std::move(right));
	}

	return left;
}

// ===== 곱셈/나눗셈: *, /, \times, \div, \cdot =====
std::unique_ptr<ASTNode> LatexMathEqParser::parseMultiplicative() {
	auto left = parsePostfix();

	while (true) {
		if (isAtEnd() || check(TokenType::OPERATOR, "$") || check(TokenType::OPERATOR, "$$") ||
			check(TokenType::OPERATOR, ")") || check(TokenType::OPERATOR, "}") ||
			check(TokenType::OPERATOR, "&")) {
			break;
		}
		// 행 구분자 \\ 또는 \end 확인
		{
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "end") break;
			if (check(TokenType::OPERATOR, "\\") && *position + 1 < tokens->size() &&
				(*tokens)[*position + 1].type == TokenType::OPERATOR && (*tokens)[*position + 1].value == "\\") {
				break;
			}
		}

		std::string op;

		if (check(TokenType::OPERATOR, "*") || check(TokenType::OPERATOR, "/")) {
			op = advance().value;
		}
		else {
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "otimes") {
				advance();
				advance();
				op = "tensor";
			}
			else if (cmd == "times" || cmd == "div" || cmd == "cdot" || cmd == "odot") {
				advance(); // consume '\'
				op = advance().value; // "times" / "div" / "cdot"
				// In math these are ordinary arithmetic: \cdot and \times multiply, \div divides.
				// Emit the standard operators so codegen evaluates them (the raw command names have
				// no codegen handler and would evaluate to 0).
				if (op == "cdot" || op == "times" || op == "odot") {
					op = "*";
				}
				else {
					op = "/";
				}
			}
			else if ((check(TokenType::IDENTIFIER) && !check(TokenType::IDENTIFIER, "_")) ||
				check(TokenType::OPERATOR, "(") || check(TokenType::OPERATOR, "{") ||
				(!cmd.empty() && cmd != "right" && !isRelationalOperator(cmd) &&
				 !isBinaryOperator(cmd) && !isArrow(cmd) && !isLogicalOperator(cmd))) {
				op = "implicit*";
			}
			else {
				break;
			}
		}

		auto right = parsePostfix();
		left = mathBinary(std::move(left), op, std::move(right));
	}

	return left;
}

// ===== 후위 연산자: ^(거듭제곱), _(첨자) =====
std::unique_ptr<ASTNode> LatexMathEqParser::parsePostfix() {
	auto node = parseSimpleExpr();
	while (match(TokenType::OPERATOR, "[")) {
		auto access = std::make_unique<ArrayAccessNode>();
		access->array = std::move(node);
		++indexDepth;
		do {
			auto axis = std::make_unique<ArrayIndexSpec>();
			axis->index = parseExpr();
			access->indices.push_back(std::move(axis));
		} while (match(TokenType::OPERATOR, ","));
		--indexDepth;
		if (!match(TokenType::OPERATOR, "]")) throw std::runtime_error("Expected ']' after tensor index.");
		node = std::move(access);
	}

	// ^와 _는 동일 항에 모두 붙을 수 있음: x_i^2, x^2_i
	while (true) {
		const bool prime = match(TokenType::OPERATOR, "'");
		if (prime || match(TokenType::OPERATOR, "^")) {
			if (!prime && check(TokenType::OPERATOR, "{") && peek(1).value == "\\" &&
				peek(2).value == "odot" && peek(3).value == "2" && peek(4).value == "}") {
				for (int i = 0; i < 5; ++i) advance();
				if (node->nodeType == ASTNodeType::IDENTIFIER) {
					auto rhs = node->clone();
					node = mathBinary(std::move(node), "*", std::move(rhs));
				} else {
					auto block = std::make_unique<BlockNode>();
					block->statements.push_back(std::make_unique<VariableDeclarationNode>("$base", nullptr, std::move(node)));
					block->statements.push_back(mathBinary(std::make_unique<IdentifierNode>("$base"), "*",
						std::make_unique<IdentifierNode>("$base")));
					node = std::move(block);
				}
				continue;
			}
			const bool bracedTop = check(TokenType::OPERATOR, "{") &&
				peek(1).type == TokenType::OPERATOR && peek(1).value == "\\" &&
				peek(2).type == TokenType::IDENTIFIER && peek(2).value == "top" &&
				peek(3).type == TokenType::OPERATOR && peek(3).value == "}";
			if (prime || bracedTop || tryPeekLatexCommand() == "top") {
				auto call = std::make_unique<FunctionCallNode>();
				call->functionName = "transpose";
				call->line = previous().line;
				call->column = previous().column;
				for (int i = 0; i < (prime ? 0 : bracedTop ? 4 : 2); ++i) advance();
				call->arguments.push_back(std::move(node));
				node = std::move(call);
				continue;
			}
			auto exponent = parseArg();
			if (exponent->nodeType == ASTNodeType::UNIT) throw std::runtime_error("Expected an exponent after '^'.");
			// In math `^` is exponentiation; emit the power operator `**` (CSEC's `^` is bitwise XOR,
			// which returns 0 on the floating-point operands typical of a formula).
			node = std::make_unique<BinaryExpressionNode>(std::move(node), "**", std::move(exponent));
		}
		else if (check(TokenType::OPERATOR, "_")) {
			advance(); // consume '_'
			auto subscript = parseArg();

			// 식별자에 첨자가 붙으면 이름에 합침: x_i → "x_i"
			auto* idNode = dynamic_cast<IdentifierNode*>(node.get());
			auto* subNode = dynamic_cast<IdentifierNode*>(subscript.get());
			auto* valNode = dynamic_cast<ValueNode*>(subscript.get());
			if (idNode && (subNode || valNode)) {
				const auto& suffix = subNode ? subNode->value : valNode->value;
				node = std::make_unique<IdentifierNode>(idNode->value + "_" + suffix);
			}
			else {
				throw std::runtime_error("Expected a named value and a simple subscript in LaTeX expression.");
			}
		}
		else {
			break;
		}
	}

	return node;
}

std::unique_ptr<ASTNode> LatexMathEqParser::parseIndexedAssignment() {
	auto expect = [&](const char* symbol) {
		if (!match(TokenType::OPERATOR, symbol))
			throw std::runtime_error(std::string("Expected '") + symbol + "' in indexed assignment.");
	};
	expect("_");
	expect("{");
	std::vector<std::unique_ptr<ForStatementNode>> axes;
	do {
		if (!match(TokenType::IDENTIFIER)) throw std::runtime_error("Expected index variable in \\forall.");
		auto loop = std::make_unique<ForallStatementNode>();
		loop->variable = previous().value;
		for (auto& axis : axes) {
			if (axis->variable == loop->variable) throw std::runtime_error("Duplicate index variable in \\forall.");
		}
		expect("<");
		++indexDepth;
		auto upper = parseAdditive();
		--indexDepth;
		loop->iterableExpr = std::make_unique<RangeExpressionNode>(
			std::make_unique<ValueNode>("0", TokenType::INTEGER_LITERAL), std::move(upper), false);
		loop->isRange = true;
		axes.push_back(std::move(loop));
	} while (match(TokenType::OPERATOR, ","));
	expect("}");
	expect("{");
	auto body = std::make_unique<BlockNode>();
	bool hasAssignment = false;
	do {
		if (match(TokenType::KEYWORD, "val")) {
			if (!match(TokenType::IDENTIFIER)) throw std::runtime_error("Expected local name in \\forall.");
			const auto name = previous().value;
			expect("=");
			body->statements.push_back(std::make_unique<VariableDeclarationNode>(name, nullptr, parseExpr()));
			continue;
		}
		std::unique_ptr<ASTNode> condition;
		if (match(TokenType::KEYWORD, "if")) {
			expect("(");
			condition = parseExpr();
			expect(")");
		}
		auto target = parsePostfix();
		if (!dynamic_cast<ArrayAccessNode*>(target.get())) throw std::runtime_error("Expected indexed target in \\forall.");
		expect("=");
		auto assignment = std::make_unique<AssignmentExpressionNode>(std::move(target), parseExpr());
		if (condition) {
			auto branch = std::make_unique<BlockNode>();
			branch->statements.push_back(std::move(assignment));
			body->statements.push_back(std::make_unique<IfStatementNode>(std::move(condition), std::move(branch)));
		} else {
			body->statements.push_back(std::move(assignment));
		}
		hasAssignment = true;
	} while (match(TokenType::OPERATOR, ";") && !check(TokenType::OPERATOR, "}"));
	if (!hasAssignment) throw std::runtime_error("Expected indexed assignment in \\forall.");
	expect("}");
	while (axes.size() > 1) {
		axes.back()->body = std::move(body);
		body = std::make_unique<BlockNode>();
		body->statements.push_back(std::move(axes.back()));
		axes.pop_back();
	}
	axes.front()->body = std::move(body);
	return std::move(axes.front());
}

std::unique_ptr<ASTNode> LatexMathEqParser::parseTerminal() {
	if (match(TokenType::OPERATOR, "\\")) {
		if (check(TokenType::IDENTIFIER)) {
			std::string command = advance().value;
			const auto split = command.find('_');
			const auto name = command.substr(0, split);
			if (command == "rsqrt") {
				auto root = std::make_unique<FunctionCallNode>();
				root->functionName = "sqrt";
				root->arguments.push_back(parseSimpleExpr());
				return mathBinary(std::make_unique<ValueNode>("1.0", TokenType::FLOAT_LITERAL), "/", std::move(root));
			}
			if (split != std::string::npos && split + 1 < command.size() &&
				(name == "sum" || name == "mean" || name == "max" || name == "softmax")) {
				const auto axis = command.substr(split + 1);
				if (axis.find_first_not_of("0123456789") != std::string::npos || !check(TokenType::OPERATOR, "("))
					throw std::runtime_error("Expected a numeric axis and a parenthesized expression in \\" + command);
				auto arg = parseSimpleExpr();
				return mathReduction(name, axis, std::move(arg));
			}
			if (command == "operatorname") {
				if (!match(TokenType::OPERATOR, "{") || !match(TokenType::IDENTIFIER))
					throw std::runtime_error("Expected a function name in \\operatorname{...}.");
				auto call = std::make_unique<FunctionCallNode>();
				call->functionName = previous().value;
				call->line = previous().line;
				call->column = previous().column;
				if (!match(TokenType::OPERATOR, "}") || !match(TokenType::OPERATOR, "("))
					throw std::runtime_error("Expected \\operatorname{name}(arguments).");
				if (match(TokenType::OPERATOR, ")")) return call;
				do {
					if (check(TokenType::OPERATOR, ",") || check(TokenType::OPERATOR, ")"))
						throw std::runtime_error("Missing argument in \\operatorname call.");
					if (match(TokenType::OPERATOR, "&")) {
						const bool mut = match(TokenType::KEYWORD, "mut");
						call->arguments.push_back(std::make_unique<PrefixExpressionNode>(
							mut ? "&mut" : "&", parsePostfix()));
					} else {
						call->arguments.push_back(parseExpr());
					}
				} while (match(TokenType::OPERATOR, ","));
				if (!match(TokenType::OPERATOR, ")"))
					throw std::runtime_error("Expected ')' after \\operatorname arguments.");
				return call;
			}

			// 명령어가 '_'로 끝나는 경우, 명령어에서 제거하고, 다음 token을 첨자 인자로 처리
			if (!command.empty() && command.back() == '_') {
				command = command.substr(0, command.size() - 1);
				(*tokens)[*position - 1].value = command;
				tokens->insert(tokens->begin() + *position, Token{ TokenType::OPERATOR, "_", peek().line, peek().column });
			}

			// \left 구분자 처리
			if (command == "nabla" && match(TokenType::OPERATOR, "_")) {
				if (!match(TokenType::OPERATOR, "{") || !match(TokenType::IDENTIFIER))
					throw std::runtime_error("Expected a variable in \\nabla_{variable}.");
				const std::string variable = previous().value;
				if (!match(TokenType::OPERATOR, "}") || !match(TokenType::IDENTIFIER))
					throw std::runtime_error("Expected a function name after \\nabla_{variable}.");
				auto call = std::make_unique<FunctionCallNode>();
				call->functionName = previous().value + "Gradient";
				call->line = previous().line;
				call->column = previous().column;
				if (!match(TokenType::OPERATOR, "("))
					throw std::runtime_error("Expected '(' after the differentiated function name.");
				do {
					if (!match(TokenType::IDENTIFIER))
						throw std::runtime_error("Expected a variable argument in the differentiated call.");
					if (call->arguments.empty() && previous().value != variable)
						throw std::runtime_error("The first argument must match the variable in \\nabla_{variable}.");
					auto id = std::make_unique<IdentifierNode>(previous().value);
					call->arguments.push_back(std::make_unique<PrefixExpressionNode>("&", std::move(id)));
				} while (match(TokenType::OPERATOR, ","));
				if (!match(TokenType::OPERATOR, ")"))
					throw std::runtime_error("Expected ')' after the differentiated arguments.");
				return call;
			}
			if (command == "forall" && check(TokenType::OPERATOR, "_")) return parseIndexedAssignment();
			if (command == "left") {
				const auto opening = peek(0).value;
				const std::string expected = opening == "(" ? ")" : opening == "[" ? "]" :
					opening == "{" ? "}" : opening == "|" ? "|" : opening == "." ? "." : "";
				if (peek(0).type != TokenType::OPERATOR || expected.empty()) throw std::runtime_error("Expected a delimiter after \\left.");
				advance();
				auto expr = parseExpr();
				if (tryPeekLatexCommand() != "right") throw std::runtime_error("Expected \\right after \\left.");
				advance();
				advance();
				const auto closing = peek(0).value;
				if (peek(0).type != TokenType::OPERATOR || (closing != ")" && closing != "]" && closing != "}" && closing != "|" && closing != ".") ||
					(opening != "." && closing != "." && closing != expected)) {
					throw std::runtime_error("Mismatched delimiter after \\right.");
				}
				advance();
				return expr;
			}

			// \begin{...} 환경 처리
			if (command == "begin") {
				if (!match(TokenType::OPERATOR, "{")) {
					throw std::runtime_error("Expected '{' after \\begin");
				}
				if (!check(TokenType::IDENTIFIER)) {
					throw std::runtime_error("Expected environment name after \\begin{");
				}
				std::string envName = advance().value;
				if (!match(TokenType::OPERATOR, "}")) {
					throw std::runtime_error("Expected '}' after environment name");
				}
				if (isMatrixEnvironment(envName)) {
					return parseMatrixEnvironment(envName);
				}
				// 알 수 없는 환경은 식별자로 처리
				return std::make_unique<IdentifierNode>("begin_" + envName);
			}

			// 폰트 명령어 처리 (예: \mathbb, \mathcal, \mathbf)
			if (isCalligraphicFont(command)) {
				auto arg = parseArg(true);

				// 인자가 식별자인 경우 특수 심볼로 매핑
				if (auto* idArg = dynamic_cast<IdentifierNode*>(arg.get())) {
					std::string letter = idArg->value;

					// \mathbb{X} → 수학적 수 집합 매핑
					if (command == "mathbb") {
						if (letter == "R") return std::make_unique<IdentifierNode>("Real");
						if (letter == "C") return std::make_unique<IdentifierNode>("Complex");
						if (letter == "N") return std::make_unique<IdentifierNode>("Natural");
						if (letter == "Z") return std::make_unique<IdentifierNode>("Integer");
						if (letter == "Q") return std::make_unique<IdentifierNode>("Rational");
						if (letter == "P") return std::make_unique<IdentifierNode>("Prime");
						if (letter == "F") return std::make_unique<IdentifierNode>("Field");
						if (letter == "H") return std::make_unique<IdentifierNode>("Quaternion");
						// 알 수 없는 문자는 접두사 형태로
						return std::make_unique<IdentifierNode>("mathbb_" + letter);
					}

					// \mathcal{X} → 캘리그래피 심볼 매핑
					if (command == "mathcal") {
						if (letter == "L") return std::make_unique<IdentifierNode>("Lagrangian");
						if (letter == "F") return std::make_unique<IdentifierNode>("Fourier");
						if (letter == "O") return std::make_unique<IdentifierNode>("BigO");
						if (letter == "P") return std::make_unique<IdentifierNode>("PowerSet");
						if (letter == "H") return std::make_unique<IdentifierNode>("Hilbert");
						if (letter == "B") return std::make_unique<IdentifierNode>("Borel");
						return std::make_unique<IdentifierNode>("mathcal_" + letter);
					}

					// \mathbf{X} → 볼드 (벡터/행렬)
					if (command == "mathbf") {
						return std::make_unique<IdentifierNode>("bf_" + letter);
					}

					// \mathit{X} → 이탤릭
					if (command == "mathit") {
						return std::make_unique<IdentifierNode>("it_" + letter);
					}

					// \mathfrak{X} → 프락투르 심볼 매핑
					if (command == "mathfrak") {
						if (letter == "g") return std::make_unique<IdentifierNode>("LieAlgebra_g");
						if (letter == "h") return std::make_unique<IdentifierNode>("LieAlgebra_h");
						if (letter == "p") return std::make_unique<IdentifierNode>("PrimeIdeal");
						if (letter == "m") return std::make_unique<IdentifierNode>("MaximalIdeal");
						return std::make_unique<IdentifierNode>("mathfrak_" + letter);
					}

					// \mathscr{X} → 스크립트
					if (command == "mathscr") {
						return std::make_unique<IdentifierNode>("mathscr_" + letter);
					}

					// 기타 폰트 명령어: 접두사_문자 형태로
					return std::make_unique<IdentifierNode>(command + "_" + letter);
				}

				// 인자가 식별자가 아닌 경우 (예: \mathbf{x+y}) → 함수 호출로 처리
				auto node = std::make_unique<FunctionCallNode>();
				node->functionName = command;
				node->arguments.push_back(std::move(arg));
				return node;
			}

			// Limit-like operators accept optional lower/upper bounds before the body:
			// \lim_{x=0} f(x), \limsup^n a_n, etc.
			if (command == "lim") {
				if (!match(TokenType::OPERATOR, "_")) throw std::runtime_error("\\lim needs a limit point, as in \\lim_{x=0}.");
				auto point = parseArg(true);
				auto* bound = dynamic_cast<BinaryExpressionNode*>(point.get());
				auto* name = bound && bound->op == "==" ? dynamic_cast<IdentifierNode*>(bound->left.get()) : nullptr;
				if (!name) throw std::runtime_error("\\lim needs a limit point written as variable = value.");
				auto& limitCount = tessera::currentSession().names.latexLimit;
				const std::string suffix = std::to_string(limitCount++);
				const std::string function = "__latex_lim_f_" + suffix;
				const std::string at = "__latex_lim_a_" + suffix;
				auto approached = std::make_unique<LambdaExpressionNode>();
				approached->arguments.push_back(std::make_unique<ParameterNode>(name->value, std::make_unique<BasicType>("Double")));
				auto result = std::make_unique<ReturnStatementNode>();
				result->expression = parseMultiplicative();
				auto body = std::make_unique<BlockNode>();
				body->statements.push_back(std::move(result));
				approached->body = std::move(body);
				auto sample = [&](const char* op) {
					auto call = std::make_unique<FunctionCallNode>();
					call->functionName = function;
					call->arguments.push_back(mathBinary(
						std::make_unique<IdentifierNode>(at), op, std::make_unique<ValueNode>("1.0e-6", TokenType::EXPONENTIAL_LITERAL)));
					return call;
				};
				auto average = mathBinary(
					mathBinary(sample("+"), "+", sample("-")), "/",
					std::make_unique<ValueNode>("2.0e0", TokenType::EXPONENTIAL_LITERAL));
				auto pointDecl = std::make_unique<VariableDeclarationNode>(at, std::make_unique<BasicType>("Double"), std::move(bound->right));
				pointDecl->hasExplicitType = true;
				auto block = std::make_unique<BlockNode>();
				block->statements.push_back(std::make_unique<VariableDeclarationNode>(function, nullptr, std::move(approached)));
				block->statements.push_back(std::move(pointDecl));
				block->statements.push_back(std::move(average));
				return block;
			}
			if (command == "liminf" || command == "limsup") {
				throw std::runtime_error("\\" + command + " is not supported in formulas yet.");
			}

			// 두 개 인자 함수 처리
			for (int i = 0; i < sizeof(functionTwoArgSymbolTable) / sizeof(functionTwoArgSymbolTable[0]); ++i) {
				if (command == functionTwoArgSymbolTable[i]) {
					auto firstArg = parseArg();
					auto secondArg = parseArg();
					if (firstArg->nodeType == ASTNodeType::UNIT ||
						(secondArg->nodeType == ASTNodeType::UNIT && (command == "frac" || command == "pow" ||
						 command == "arctan2" || command == "binom"))) {
						throw std::runtime_error("Missing argument for \\" + command + ".");
					}

					auto node = std::make_unique<FunctionCallNode>();
					node->functionName = command;
					node->arguments.push_back(firstArg ? std::move(firstArg) : std::make_unique<UnitNode>());
					node->arguments.push_back(secondArg ? std::move(secondArg) : std::make_unique<UnitNode>());
					return node;
				}
			}

			// 한 개 인자 함수 처리
			for (int i = 0; i < sizeof(functionOneArgSymbolTable) / sizeof(functionOneArgSymbolTable[0]); ++i) {
				if (command == functionOneArgSymbolTable[i]) {
					auto arg = parseArg();
					if (arg->nodeType == ASTNodeType::UNIT) throw std::runtime_error("Missing argument for \\" + command + ".");

					auto node = std::make_unique<FunctionCallNode>();
					node->functionName = command;
					node->arguments.push_back(arg ? std::move(arg) : std::make_unique<UnitNode>());
					return node;
				}
			}

			// 그리스 문자 처리
			for (int i = 0; i < sizeof(greekLetterSymbolTable) / sizeof(greekLetterSymbolTable[0]); ++i) {
				if (command == greekLetterSymbolTable[i]) {
					return std::make_unique<IdentifierNode>(command);
				}
			}

			// 상수 처리
			for (int i = 0; i < sizeof(constantSymbolTable) / sizeof(constantSymbolTable[0]); ++i) {
				if (command == constantSymbolTable[i]) {
					return std::make_unique<IdentifierNode>(command);
				}
			}

			// 관계 연산자 처리 (단독 출현 시 식별자로)
			if (isRelationalOperator(command)) {
				return std::make_unique<IdentifierNode>(command);
			}

			// 이항 연산자 처리
			if (isBinaryOperator(command)) {
				return std::make_unique<IdentifierNode>(command);
			}

			// 화살표 처리
			if (isArrow(command)) {
				return std::make_unique<IdentifierNode>(command);
			}

			// 논리 연산자 처리
			if (isLogicalOperator(command)) {
				return std::make_unique<IdentifierNode>(command);
			}

			// 기타 심볼 처리 (infty, emptyset, partial, nabla 등)
			if (isMiscSymbol(command)) {
				return std::make_unique<IdentifierNode>(command);
			}

			// 집계 함수 처리 (sum, int, prod 등)
			for (int i = 0; i < sizeof(aggregateFunctionSymbolTable) / sizeof(aggregateFunctionSymbolTable[0]); ++i) {
				if (command == aggregateFunctionSymbolTable[i]) {
					if (command != "sum" && command != "prod" && command != "int") {
						throw std::runtime_error("\\" + command + " is not supported in formulas yet.");
					}
					std::unique_ptr<ASTNode> lower;
					std::unique_ptr<ASTNode> upper;
					while (check(TokenType::OPERATOR, "^") || check(TokenType::OPERATOR, "_")) {
						auto& limit = advance().value == "^" ? upper : lower;
						if (limit) throw std::runtime_error("Duplicate limit for \\" + command + ".");
						limit = parseArg(true);
					}
					if (!lower || !upper) throw std::runtime_error("\\" + command + " needs a lower and an upper limit.");

					if (command == "sum" || command == "prod") {
						auto* binding = dynamic_cast<BinaryExpressionNode*>(lower.get());
						if (!binding) throw std::runtime_error("Expected binary expression in lower limit.");
						if (binding->op != "==") throw std::runtime_error("Expected '=' operator in lower limit.");
						auto* name = dynamic_cast<IdentifierNode*>(binding->left.get());
						if (!name) throw std::runtime_error("Expected identifier on the left side of '=' in lower limit.");
						auto node = std::make_unique<ForStatementNode>();
						node->variable = name->value;
						node->iterableExpr = std::make_unique<RangeExpressionNode>(std::move(binding->right), std::move(upper), true);
						node->isRange = true;
						auto& accumulatorCount = tessera::currentSession().names.latexAccumulator;
						const std::string accumulator = "__latex_" + command + "_" + std::to_string(accumulatorCount++);
						auto step = mathBinary(
							std::make_unique<IdentifierNode>(accumulator), command == "sum" ? "+" : "*", parseMultiplicative());
						auto blockNode = std::make_unique<BlockNode>();
						blockNode->statements.push_back(
							std::make_unique<AssignmentExpressionNode>(std::make_unique<IdentifierNode>(accumulator), std::move(step)));
						node->body = std::move(blockNode);

						auto initial = std::make_unique<VariableDeclarationNode>(
							accumulator, std::make_unique<BasicType>("Double"),
							std::make_unique<ValueNode>(command == "sum" ? "0.0e0" : "1.0e0", TokenType::EXPONENTIAL_LITERAL), true);
						initial->hasExplicitType = true;
						auto aggregate = std::make_unique<BlockNode>();
						aggregate->statements.push_back(std::move(initial));
						aggregate->statements.push_back(std::move(node));
						aggregate->statements.push_back(std::make_unique<IdentifierNode>(accumulator));
						return aggregate;
					}
					std::string variable = "x";
					if (auto* bound = dynamic_cast<BinaryExpressionNode*>(lower.get()); bound && bound->op == "==") {
						auto* name = dynamic_cast<IdentifierNode*>(bound->left.get());
						if (!name) throw std::runtime_error("Expected identifier in integral lower limit.");
						variable = name->value;
						auto start = std::move(bound->right);
						lower = std::move(start);
					}
					auto integrand = std::make_unique<LambdaExpressionNode>();
					integrand->capturesByReference = true;
					integrand->arguments.push_back(std::make_unique<ParameterNode>(variable, std::make_unique<BasicType>("Double")));
					auto result = std::make_unique<ReturnStatementNode>();
					result->expression = parseMultiplicative();
					auto body = std::make_unique<BlockNode>();
					body->statements.push_back(std::move(result));
					integrand->body = std::move(body);
					auto call = std::make_unique<FunctionCallNode>();
					call->functionName = "integral";
					call->arguments.push_back(std::move(integrand));
					call->arguments.push_back(std::move(lower));
					call->arguments.push_back(std::move(upper));
					return call;
				}
			}

			// 인식할 수 없는 명령어는 식별자로 처리
			return std::make_unique<IdentifierNode>(command);
		}
		else {
			throw std::runtime_error("Expected command name after '\\'");
		}
	}
	else if (match(TokenType::INTEGER_LITERAL) || match(TokenType::FLOAT_LITERAL) ||
		match(TokenType::EXPONENTIAL_LITERAL) || match(TokenType::HEX_LITERAL) ||
		match(TokenType::BINARY_LITERAL) || match(TokenType::OCTAL_LITERAL)) {
		// 숫자 리터럴 처리
		const auto& token = previous();
		if (token.type == TokenType::FLOAT_LITERAL || token.type == TokenType::EXPONENTIAL_LITERAL) {
			return std::make_unique<ValueNode>(token.value, TokenType::FLOAT_LITERAL);
		}
		if (indexDepth) return std::make_unique<ValueNode>(token.value, token.type);
		const IntegerLiteral literal(token.type, token.value);
		const int base = literal.base ? literal.base : (literal.digits[0] == '0' ? 8 : 10);
		const auto end = token.value.data() + token.value.size();
		unsigned long long value = 0;
		auto parsed = std::from_chars(literal.digits, end, value, base);
		if (parsed.ec == std::errc::result_out_of_range) throw std::runtime_error("Integer literal out of range in LaTeX expression.");
		if (parsed.ec != std::errc{} || parsed.ptr != end) throw std::runtime_error("Invalid integer literal in LaTeX expression.");
		return std::make_unique<ValueNode>(std::to_string(value), TokenType::FLOAT_LITERAL);
	}
	else if (match(TokenType::IDENTIFIER)) {
		// 식별자 처리
		return std::make_unique<IdentifierNode>(previous().value);
	}
	return nullptr;
}

std::unique_ptr<ASTNode> LatexMathEqParser::parseSimpleExpr() {
	// 괄호 그룹: ( expr )
	if (match(TokenType::OPERATOR, "(")) {
		auto expr = parseExpr();
		if (!match(TokenType::OPERATOR, ")")) throw std::runtime_error("Expected ')' in LaTeX expression.");
		return expr;
	}
	// 중괄호 그룹: { expr }
	else if (match(TokenType::OPERATOR, "{")) {
		auto expr = parseExpr();
		if (!match(TokenType::OPERATOR, "}")) throw std::runtime_error("Expected '}' in LaTeX expression.");
		return expr;
	}
	// 단항 연산자: -, +
	else if (check(TokenType::OPERATOR, "-") || check(TokenType::OPERATOR, "+")) {
		std::string op = advance().value; // 연산자를 먼저 저장
		auto operand = parsePostfix();
		return std::make_unique<UnaryExpressionNode>(op, std::move(operand));
	}

	auto terminal = parseTerminal();
	if (!terminal) {
		throw std::runtime_error("Expected an operand in LaTeX expression.");
	}
	return terminal;
}

std::unique_ptr<ASTNode> LatexMathEqParser::parseArg(bool isBrace) {
	// 파라미터 필수 함수 (중괄호 필수)
	if (isBrace && !check(TokenType::OPERATOR, "{")) {
		throw std::runtime_error("Expected '{' to start argument.");
	}

	if (match(TokenType::OPERATOR, "{")) {
		auto expr = parseExpr();
		if (!match(TokenType::OPERATOR, "}")) throw std::runtime_error("Expected '}' in LaTeX expression.");
		return expr;
	}
	else if (match(TokenType::OPERATOR, "(")) {
		auto expr = parseExpr();
		if (!match(TokenType::OPERATOR, ")")) throw std::runtime_error("Expected ')' in LaTeX expression.");
		return expr;
	}
	else {
		auto terminal = parseTerminal();
		return terminal ? std::move(terminal) : std::make_unique<UnitNode>();
	}
}

// ===== LaTeX 심볼 인식 함수들 =====

bool LatexMathEqParser::isRelationalOperator(const std::string& symbol) const {
	for (int i = 0; i < sizeof(relationalOperatorSymbolTable) / sizeof(relationalOperatorSymbolTable[0]); ++i) {
		if (symbol == relationalOperatorSymbolTable[i]) {
			return true;
		}
	}
	return false;
}

bool LatexMathEqParser::isBinaryOperator(const std::string& symbol) const {
	for (int i = 0; i < sizeof(binaryOperatorSymbolTable) / sizeof(binaryOperatorSymbolTable[0]); ++i) {
		if (symbol == binaryOperatorSymbolTable[i]) {
			return true;
		}
	}
	return false;
}

bool LatexMathEqParser::isArrow(const std::string& symbol) const {
	for (int i = 0; i < sizeof(arrowSymbolTable) / sizeof(arrowSymbolTable[0]); ++i) {
		if (symbol == arrowSymbolTable[i]) {
			return true;
		}
	}
	return false;
}

bool LatexMathEqParser::isMiscSymbol(const std::string& symbol) const {
	for (int i = 0; i < sizeof(miscSymbolSymbolTable) / sizeof(miscSymbolSymbolTable[0]); ++i) {
		if (symbol == miscSymbolSymbolTable[i]) {
			return true;
		}
	}
	return false;
}

bool LatexMathEqParser::isLogicalOperator(const std::string& symbol) const {
	for (int i = 0; i < sizeof(logicalOperatorSymbolTable) / sizeof(logicalOperatorSymbolTable[0]); ++i) {
		if (symbol == logicalOperatorSymbolTable[i]) {
			return true;
		}
	}
	return false;
}

bool LatexMathEqParser::isCalligraphicFont(const std::string& symbol) const {
	for (int i = 0; i < sizeof(calligraphicFontSymbolTable) / sizeof(calligraphicFontSymbolTable[0]); ++i) {
		if (symbol == calligraphicFontSymbolTable[i]) {
			return true;
		}
	}
	return false;
}

bool LatexMathEqParser::isMatrixEnvironment(const std::string& name) const {
	for (int i = 0; i < sizeof(matrixEnvironmentTable) / sizeof(matrixEnvironmentTable[0]); ++i) {
		if (name == matrixEnvironmentTable[i]) {
			return true;
		}
	}
	return false;
}

std::unique_ptr<ASTNode> LatexMathEqParser::parseMatrixEnvironment(const std::string& envType) {
	// 행렬 환경의 행과 열을 파싱
	// 행 구분자: \\ (연속 백슬래시 두 개)
	// 열 구분자: &
	// 종료: \end{envType}

	auto matrix = std::make_unique<ArrayLiteralNode>();

	while (true) {
		if (isAtEnd()) {
			throw std::runtime_error("Unexpected end of input inside matrix environment '" + envType + "'");
		}

		// \end{envType} 확인
		{
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "end") {
				advance(); // consume '\'
				advance(); // consume 'end'
				if (!match(TokenType::OPERATOR, "{")) {
					throw std::runtime_error("Expected '{' after \\end");
				}
				if (!check(TokenType::IDENTIFIER) || peek().value != envType) {
					throw std::runtime_error("Expected \\end{" + envType + "}");
				}
				advance(); // consume envType
				if (!match(TokenType::OPERATOR, "}")) {
					throw std::runtime_error("Expected '}' after \\end{" + envType);
				}
				break;
			}
		}

		// 한 행 파싱
		auto row = std::make_unique<ArrayLiteralNode>();

		// 첫 번째 셀 파싱
		row->elements.push_back(parseExpr());
		while (match(TokenType::OPERATOR, "&")) {
			row->elements.push_back(parseExpr());
		}
		matrix->elements.push_back(std::move(row));

		// 행 구분자 \\ 확인 (연속 OPERATOR '\' 토큰 두 개)
		if (check(TokenType::OPERATOR, "\\") && *position + 1 < tokens->size() &&
			(*tokens)[*position + 1].type == TokenType::OPERATOR && (*tokens)[*position + 1].value == "\\") {
			advance(); // consume first '\'
			advance(); // consume second '\'
			continue;
		}


		// \end 확인 (행 구분자 없이 마지막 행)
		{
			std::string cmd = tryPeekLatexCommand();
			if (cmd == "end") {
				continue; // 루프 상단에서 \end 처리
			}
		}

		throw std::runtime_error("Expected '\\\\' or \\end{" + envType + "} in matrix environment");
	}

	return matrix;
}
