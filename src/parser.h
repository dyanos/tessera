#pragma once

#include "token.h"
#include "ast.h"
#include "TemplateDeclarationNode.h"
#include <vector>
#include <memory>
#include <stdexcept>
#include "operator_groups.h"

class ClassBodyNode;
class FunctionDeclarationNode;
struct FunctionMetadata;
class VariableDeclarationNode;
class ParameterNode;
class BlockNode;

class Parser {
public:
    inline static bool experimentalDeferredLambda = false;
    Parser(std::vector<Token>& tokens);
    std::unique_ptr<ASTNode> parse(bool recover = false);
    size_t parseFragment(int kind);
    std::unique_ptr<ASTNode> parseGeneratedExpression() {
        quietErrors = true;
        auto result = parseExpression();
        if (!result || !isAtEnd()) throw std::runtime_error("TM_RESULT_TYPE: expected one expression");
        return result;
    }
    bool fragmentMode = false;
    bool quietErrors = false;
    std::vector<std::string> inheritedTemplateTypeParams;

private:
    struct SyntaxError : std::runtime_error { using std::runtime_error::runtime_error; };
    bool recoverErrors = false;
    size_t syntaxErrors = 0;
    std::unique_ptr<ASTNode> parseNextStatement(bool topLevel);
    bool atMacroCall() const;
    bool atMacroAttribute() const;
    void expandMacroCall(bool expressionPosition);
    void expandMacroAttribute();
    void skipMacroCall();
    void collectMacroDefinitions();
    OperatorGroups operatorGroups;
    std::unordered_map<std::string, std::string> infixGroups;
    std::unordered_set<std::string> customPrefix, customPostfix;
    void collectOperatorDeclarations();
    void validateGlobalOperator(const FunctionDeclarationNode& function);
    std::vector<Token>& tokens;
    size_t position;
    std::vector<size_t> positionStack;

    bool isAtEnd() const;
    const Token& peek(int pos = -1) const;
    const Token& advance();
    const Token& previous() const;
    bool check(TokenType type, const std::string& value = "") const;
    bool match(TokenType type, const std::string& value = "");
    // Match a word by text whether it lexes as a KEYWORD or an IDENTIFIER. Used for contextual
    // keywords (e.g. the physics-DSL body words `dt`, `step`, `from`) that are meaningful only inside
    // their construct and are ordinary identifiers everywhere else.
    bool checkWord(const std::string& value) const;
    bool matchWord(const std::string& value);
    void expectWord(const std::string& value);
    void expectClosingAngle();
    // `requires e` / `ensures e` / `invariant e` / `decreases e` clauses (contextual words) for `node`,
    // written inline or inside `[% ... %]` blocks.
    void parseContractClauses(ASTNode& node, bool functionClauses, FunctionMetadata* metadata = nullptr);
    void parseFunctionMetadata(FunctionMetadata& metadata);
    void parseContractClauseList(ASTNode& node, bool functionClauses);
    void parseSpecificationDeclarations(std::vector<std::unique_ptr<ASTNode>>& out);
    std::unique_ptr<ASTNode> parseGhostBlock();
    int specificationParseDepth = 0;
    std::unique_ptr<ASTNode> parseStatementWithoutLine();
    std::unique_ptr<ASTNode> parseLocated(std::unique_ptr<ASTNode> (Parser::*parseNode)());
    std::unique_ptr<ASTNode> parseExpressionBody();
    std::unique_ptr<ASTNode> parseSimpleExpressionBody();
    bool matchIdentifierName();
    // A member or method name: an identifier, or a keyword after '.' / 'def' (`frame.filter(...)`).
    bool matchMemberName();
    std::unique_ptr<ASTNode> parseCallArgument();
    std::unique_ptr<ASTNode> parsePattern();
    std::unique_ptr<ASTNode> parseEnumDeclaration();
    std::unique_ptr<ASTNode> parseInterfaceDeclaration();
    // 현재 Token position 저장/복원
    bool saveTokenPosition();
    void restoreTokenPosition();
    void discardTokenPosition();

    // Active template type parameter names (set while parsing a template declaration)
    std::vector<std::string> templateTypeParams;
    // Full template parameter info (set by parseTemplateParameters)
    std::vector<TemplateParam> currentTemplateParams;

    // import, class, object, template....
	std::unique_ptr<ASTNode> parseTopStatement();
    std::vector<std::string> parseTemplateParameters();

    std::unique_ptr<ASTNode> parseAnnotationStatement();
	std::unique_ptr<ASTNode> parseAnnotationExpression();
	std::unique_ptr<ASTNode> parseImportStatement();
	std::unique_ptr<ASTNode> parseClassDeclaration(bool isExternal=false);
    std::unique_ptr<ClassBodyNode> parseClassBody();
    std::vector<std::string> classScopes;
    std::unordered_set<std::string> nestedTypeNames;
    std::vector<std::unique_ptr<ASTNode>> nestedDeclarations;
    void collectNestedTypeNames();
    std::string parseTypeName();
    std::unique_ptr<ASTNode> parseObjectDeclaration(bool isExternal=false);


    std::unique_ptr<ASTNode> parseStatement();
    std::unique_ptr<FunctionDeclarationNode> parseFunctionDeclaration(bool isExternal=false, bool optionalBody=false);
	std::unique_ptr<VariableDeclarationNode> parseVariableDeclaration(bool isMutable);
    std::unique_ptr<ASTNode> parseIfStatement();
    std::unique_ptr<ASTNode> parseForStatement();
    std::unique_ptr<ASTNode> parseWhileStatement();
    std::unique_ptr<ASTNode> parseMapStatement();
    std::unique_ptr<ASTNode> parsePMapStatement();
    std::unique_ptr<ASTNode> parseReduceStatement();
    std::unique_ptr<ASTNode> parsePReduceStatement();
    std::unique_ptr<ASTNode> parseFilterStatement();
    std::unique_ptr<ASTNode> parseMoleculeSimulationExpression();
    std::unique_ptr<ASTNode> parseCfdSimulationExpression();
    std::unique_ptr<ASTNode> parseProteinMcmcExpression();
    std::unique_ptr<ASTNode> parseOdeSimulationExpression();
    std::unique_ptr<ASTNode> parseLambdaExpression();
    std::unique_ptr<ASTNode> parseSimpleExpression();
    bool looksLikeDictLiteral() const;
    std::unique_ptr<ASTNode> parseDictLiteral();
    bool looksLikeSetLiteral() const;
    std::unique_ptr<ASTNode> parseSetLiteral();
    std::unique_ptr<ASTNode> parseInlineMathLatex();
    std::unique_ptr<ASTNode> parseBlockMathLatex();
    std::unique_ptr<ASTNode> parseLatexCommand();
    std::unique_ptr<ASTNode> parseAssignmentExpression();
	std::unique_ptr<ASTNode> parsePrimaryExpression();
	std::unique_ptr<ASTNode> parseStringBuildExpression();
	std::unique_ptr<ASTNode> parseComparisonExpression();
    std::unique_ptr<ASTNode> parseShiftExpression(const std::string& parent = {});
	std::unique_ptr<ASTNode> parseEqualityExpression();
    std::unique_ptr<ASTNode> parseConditionExpression();
	std::unique_ptr<ASTNode> parseAndExpression();
	std::unique_ptr<ASTNode> parseOrExpression();
	std::unique_ptr<ASTNode> parseXorExpression();
    std::unique_ptr<ASTNode> parseBitwiseOrExpression();
    std::unique_ptr<ASTNode> parseBitwiseAndExpression();
	std::unique_ptr<ASTNode> parseUnaryExpression();
	std::unique_ptr<ASTNode> parsePostfixExpression();
    std::unique_ptr<ASTNode> parsePrefixExpression();
    std::unique_ptr<ASTNode> parsePipelineExpression();
    std::unique_ptr<ASTNode> parseCoalesceExpression();
    std::unique_ptr<ASTNode> requireOperand(std::unique_ptr<ASTNode> operand, const std::string& op);
    std::unique_ptr<ASTNode> parseComparisonChain(std::vector<std::unique_ptr<ASTNode>> operands, const std::vector<std::string>& ops);
    std::unique_ptr<ASTNode> parsePatternTest(std::unique_ptr<ASTNode> value);
    bool looksLikeShortLambda() const;
    bool isOrderingOperatorToken() const;
    std::unique_ptr<ASTNode> parseShortLambda();
    bool looksLikeLetElse() const;
    std::unique_ptr<ASTNode> parseLetElse(bool isMutable);
    std::unique_ptr<ASTNode> parseExpression();
    std::vector<std::unique_ptr<ASTNode>> parseArgumentList();
    std::unique_ptr<Type> parseTemplateArgumentAsType();
    std::unique_ptr<Type> parseAllocationTypeArgument(bool tensorAxis);

    std::vector<std::unique_ptr<ASTNode>> parseCallParameterList();
    std::vector<std::unique_ptr<ParameterNode>> parseParameterList(bool constructor = false);
    std::unique_ptr<ParameterNode> parseParameter();
    std::unique_ptr<Type> parseType();
    std::unique_ptr<Type> parseTypePrimary();
    std::unique_ptr<BlockNode> parseBlock();

    void expect(TokenType type, const std::string& value = "");
    void error(const std::string& message);
    std::string tokenTypeToString(TokenType type) const;
};
