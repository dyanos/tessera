#include "parser.h"
#include "all_ast.h"

std::unique_ptr<ASTNode> Parser::parseAnnotationStatement() {
	if (match(TokenType::OPERATOR, "[@")) {
		if (check(TokenType::IDENTIFIER) || check(TokenType::KEYWORD)) {
			auto simpleExpr = parseAnnotationExpression();
			expect(TokenType::OPERATOR, "]");
			auto attributeNode = std::make_unique<AttributeNode>();
			attributeNode->expr = std::move(simpleExpr);
			return attributeNode;
		}
		else {
			error("Expected identifier after '@' for attribute");
			return nullptr;
		}
	}

	return nullptr;
}

std::unique_ptr<ASTNode> Parser::parseImportStatement() {
	std::vector<std::string> pathComponents;

	do {
		if (matchIdentifierName()) {
			pathComponents.push_back(previous().value);
		}
		else {
			error("Expected identifier in import statement");
			return nullptr;
		}
	} while (match(TokenType::OPERATOR, "."));

	// `import a.b = name;` -- the alias is applied during import expansion (src/import_alias.h);
	// an import that reaches the parser was not resolved, so only its syntax is checked here.
	if (match(TokenType::OPERATOR, "=")) {
		if (!matchIdentifierName()) {
			error("Expected an alias name after '=' in import statement");
			return nullptr;
		}
	}

	auto importNode = std::make_unique<ImportNode>();
	importNode->path = pathComponents;
	return importNode;
}

void Parser::collectNestedTypeNames() {
	size_t i = position;
	auto at = [&](const char* value) {
		return i < tokens.size() && tokens[i].value == value;
	};
	auto skipArguments = [&]() {
		if (!at("(")) return;
		int depth = 0;
		do {
			if (tokens[i].type == TokenType::OPERATOR) {
				if (at("(")) ++depth;
				if (at(")")) --depth;
			}
			++i;
		} while (depth && i < tokens.size());
	};
	skipArguments();
	if (at("extends")) {
		i += 2;
		while (at(".")) i += 2;
		skipArguments();
	}
	if (at("implements")) {
		i += 2;
		while (at(",")) i += 2;
	}
	if (!at("{")) return;
	int depth = 1;
	while (++i + 1 < tokens.size() && depth) {
		if (tokens[i].type == TokenType::OPERATOR) {
			if (at("{")) ++depth;
			if (at("}")) --depth;
		} else if (depth == 1 && tokens[i].type == TokenType::KEYWORD &&
			(at("class") || at("struct")) && tokens[i - 1].value != ".") {
			nestedTypeNames.insert(classScopes.back() + "." + tokens[i + 1].value);
		}
	}
}

std::string Parser::parseTypeName() {
	std::string name = previous().value;
	for (auto scope = classScopes.rbegin(); scope != classScopes.rend(); ++scope) {
		auto candidate = *scope + "." + name;
		if (nestedTypeNames.count(candidate)) {
			name = std::move(candidate);
			break;
		}
	}
	while (match(TokenType::OPERATOR, ".")) {
		if (!matchIdentifierName()) error("Expected type name after '.'");
		name += "." + previous().value;
	}
	return name;
}

std::unique_ptr<ASTNode> Parser::parseClassDeclaration(bool isExternal) {
	const bool structDeclaration = previous().value == "struct";
	if (matchIdentifierName()) {
		std::string className = previous().value;
		if (!classScopes.empty()) {
			className = classScopes.back() + "." + className;
			nestedTypeNames.insert(className);
		}
		classScopes.push_back(className);
		if (!isExternal) collectNestedTypeNames();

		std::vector<std::unique_ptr<ParameterNode>> constructorParams;
		if (match(TokenType::OPERATOR, "(")) {
			constructorParams = parseParameterList(true);
			expect(TokenType::OPERATOR, ")");
		}

		std::string superClassName;
		if (match(TokenType::KEYWORD, "extends")) {
			if (match(TokenType::IDENTIFIER)) {
				superClassName = parseTypeName();
			}
			else {
				error("Expected superclass name after 'extends'");
			}
		}
		std::unique_ptr<BlockNode> parentArguments;
		if (structDeclaration && !superClassName.empty() && match(TokenType::OPERATOR, "(")) {
			parentArguments = std::make_unique<BlockNode>();
			parentArguments->statements = parseCallParameterList();
		}
		std::vector<std::string> interfaces;
		if (matchWord("implements")) {
			do {
				expect(TokenType::IDENTIFIER);
				interfaces.push_back(previous().value);
			} while (match(TokenType::OPERATOR, ","));
		}

		std::unique_ptr<ClassBodyNode> classBody = nullptr;
		if (isExternal == false) {
			if (match(TokenType::OPERATOR, "{")) {
				classBody = parseClassBody();
				expect(TokenType::OPERATOR, "}");
			}
			else {
				classBody = std::make_unique<ClassBodyNode>();
				match(TokenType::OPERATOR, ";");
			}
		}

		if (classBody) {
			for (auto it = classBody->fields.begin(); it != classBody->fields.end();) {
				auto* field = dynamic_cast<VariableDeclarationNode*>(it->get());
				if (!field || field->initializer || field->isMutable || !field->type) {
					++it;
					continue;
				}
				for (const auto& param : constructorParams) {
					if (param->name == field->name) error("Duplicate constructor field '" + field->name + "'");
				}
				for (const auto& other : classBody->fields) {
					auto* sibling = dynamic_cast<VariableDeclarationNode*>(other.get());
					if (sibling && sibling != field && sibling->name == field->name)
						error("Duplicate constructor field '" + field->name + "'");
				}
				auto param = std::make_unique<ParameterNode>(field->name, std::move(field->type));
				param->line = field->line;
				param->column = field->column;
				constructorParams.push_back(std::move(param));
				it = classBody->fields.erase(it);
			}
		}

		auto classNode = std::make_unique<ClassDeclarationNode>(className, constructorParams, superClassName, std::move(classBody));
		classNode->parentArguments = std::move(parentArguments);
		classNode->interfaces = std::move(interfaces);
		classNode->isStruct = structDeclaration;
		classScopes.pop_back();
		return classNode;
	}
	else {
		error("Expected class name after 'class'");
		return nullptr;
	}
}

std::unique_ptr<VariableDeclarationNode> Parser::parseVariableDeclaration(bool isMutable) {
	const int declarationLine = previous().line;
	const int declarationColumn = previous().column;
	std::string latexName;
	if (match(TokenType::OPERATOR, "$")) {
		auto nameNode = parseInlineMathLatex();
		auto* identifier = dynamic_cast<IdentifierNode*>(nameNode.get());
		if (!identifier || !match(TokenType::OPERATOR, "$")) {
			error("Expected a single LaTeX name between '$' and '$' after 'val' or 'var'");
			return nullptr;
		}
		latexName = identifier->value;
	}
	if (!latexName.empty() || matchIdentifierName()) {
		std::string varName = latexName.empty() ? previous().value : latexName;
		std::unique_ptr<Type> varType;
		std::unique_ptr<ASTNode> initializer;
		bool hasExplicitType = false;

		if (match(TokenType::OPERATOR, ":")) {
			hasExplicitType = true;
			varType = parseType();
		}
		else {
			varType = nullptr;
		}

		if (match(TokenType::OPERATOR, "=")) {
			initializer = parseExpression();
		}
		else if (!isMutable && varType && varType->getKind() == Type::Kind::FUNCTION && !experimentalDeferredLambda) {
			error("Function-typed val '" + varName + "' requires an initializer at declaration (use --experimental-deferred-lambda to opt in)");
		}
		else if (isMutable || !hasExplicitType) {
			error("Expected '=' in variable declaration");
		}

		// TODO: initializer?? ???? ??? ?????? ?????? ??
		if (varType == nullptr) {
			if (initializer) {
				varType = initializer->getType();

				if (!varType) {
					//error("Cannot infer type of '" + varName + "'");
					varType = std::make_unique<UnknownType>();
				}
			}
		}

		auto varDecl = std::make_unique<VariableDeclarationNode>();
		varDecl->line = declarationLine;
		varDecl->column = declarationColumn;
		varDecl->name = varName;
		varDecl->type = std::move(varType);
		varDecl->initializer = std::move(initializer);
		varDecl->isMutable = isMutable;
		varDecl->hasExplicitType = hasExplicitType;

		return varDecl;
	}
	else {
		error("Expected identifier after 'val' or 'var'");
		return nullptr;
	}
}

std::unique_ptr<FunctionDeclarationNode> Parser::parseFunctionDeclaration(bool isExternal, bool optionalBody) {
    const int declarationLine = previous().line;
    const int declarationColumn = previous().column;
    std::string functionName;
    if (match(TokenType::KEYWORD, "operator")) {
        expect(TokenType::OPERATOR);
        functionName = "operator" + previous().value;
    }
    else {
	    // A keyword may name a method (`def filter(...)`), which is then called as `x.filter(...)`.
	    if (!matchMemberName()) {
		    expect(TokenType::IDENTIFIER);
	    }
	    functionName = previous().value;
    }

	expect(TokenType::OPERATOR, "(");
	auto parameters = parseParameterList();
	expect(TokenType::OPERATOR, ")");

	std::unique_ptr<Type> returnType;
	if (match(TokenType::OPERATOR, ":")) {
		returnType = parseType();
	}
	else {
		returnType = std::make_unique<BasicType>("Unit");
	}

	// `requires` / `ensures` clauses sit between the signature and the body.
	auto contractHolder = std::make_unique<BlockNode>();
	FunctionMetadata metadata;
	parseContractClauses(*contractHolder, true, isExternal || specificationParseDepth ? nullptr : &metadata);
	const bool annotated = metadata.effects || metadata.cost || metadata.memory || metadata.parallelizable;

	std::unique_ptr<BlockNode> body = nullptr;
	if (!isExternal) {
		if (match(TokenType::OPERATOR, "{")) {
			body = parseBlock();
		}
		else if (match(TokenType::OPERATOR, "=")) {
			auto expr = parseExpression();
			body = std::make_unique<BlockNode>();
			if (returnType && !returnType->isVoidTy() && returnType->getName() != "Unit") {
				auto returnNode = std::make_unique<ReturnStatementNode>();
				returnNode->expression = std::move(expr);
				body->statements.push_back(std::move(returnNode));
			}
			else {
				body->statements.push_back(std::move(expr));
			}
		}
		else if (!optionalBody || annotated) {
			error("Expected '{' or '=' after function declaration");
		}
	}

	auto function = std::make_unique<FunctionDeclarationNode>(functionName, parameters, std::move(returnType), std::move(body));
	function->line = declarationLine;
	function->column = declarationColumn;
	function->contracts = contractHolder->contracts;
	if (annotated) function->metadata = std::move(metadata);
	return function;
}

std::unique_ptr<ASTNode> Parser::parseObjectDeclaration(bool isExternal) {
	if (matchIdentifierName()) {
		std::string objectName = previous().value;
		std::unique_ptr<ASTNode> body = nullptr;
		if (isExternal == false) {
			if (match(TokenType::OPERATOR, "{")) {
				body = parseBlock();
			}
			else if (match(TokenType::OPERATOR, "=")) {
				auto blockNode = std::make_unique<BlockNode>();
				if (match(TokenType::OPERATOR, "{")) {
					blockNode = parseBlock();
				}
				else {
					auto expr = parseExpression();
					blockNode->statements.push_back(std::move(expr));
				}
				body = std::move(blockNode);
			}
			else {
				error("Expected '{' after object declaration");
			}
		}
		auto objDecl = std::make_unique<ObjectDeclarationNode>();
		objDecl->name = objectName;
		objDecl->body = std::move(body);
		return objDecl;
	}
	else {
		error("Expected object name after 'object'");
		return nullptr;
	}
}
