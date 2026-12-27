#pragma once

#include "ast.h"

struct EnumInfo;
class TypeChecker;
class ClassDeclarationNode;
class TemplateDeclarationNode;
struct ClassSymbol;
struct TemplateSymbol;

namespace checker_rules {
bool isTensorLikeType(const std::unique_ptr<Type>&);
bool containsNamedAxes(const Type*);
bool isI64IntegerAlias(const std::unique_ptr<Type>&);
bool isIntegerTypeName(const std::unique_ptr<Type>&);
bool isArrayVectorAlias(const std::unique_ptr<Type>&, const std::unique_ptr<Type>&);
bool isOwnedMoveCheckedType(const Type*);
bool isMoveCheckedType(const Type*);
bool isCopyType(const Type*);
bool containsLoopExit(ASTNode*);
bool statementLeavesLoop(const ASTNode*, bool);
bool wrapInToString(std::unique_ptr<ASTNode>&, TypeChecker&);
void narrowArgumentsToFloat(std::vector<std::unique_ptr<ASTNode>>&, const std::vector<std::vector<const Type*>>&);
ClassSymbol* ensureClassSymbol(ClassDeclarationNode&);
TemplateSymbol* ensureTemplateSymbol(TemplateDeclarationNode&);
std::vector<std::vector<const Type*>> methodParameterLists(const std::string&, const std::string&, size_t);
std::vector<std::vector<const Type*>> constructorParameterLists(const std::string&, size_t);
bool canInitializeOwnershipType(const Type*, const Type*);
std::unique_ptr<Type> unwrappedOwnershipType(const Type*);
bool sameFirstTypeArgument(const Type*, const Type*);
bool returnTypeMatches(const std::unique_ptr<Type>&, const std::unique_ptr<Type>&);
bool isArrayVectorType(const std::unique_ptr<Type>&);
std::unique_ptr<Type> collectionElementType(const std::unique_ptr<Type>&);
bool narrowDoubleLiteralsToFloat(ASTNode*, bool);
bool invalidInitializer(const std::unique_ptr<Type>&, const std::unique_ptr<Type>&);
bool isAssignableType(const Type*, const Type*);
void unifyEnumType(const Type*, const Type*, const EnumInfo&, std::vector<std::unique_ptr<Type>>&);
}
