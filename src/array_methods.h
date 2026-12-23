#pragma once
#include "ast.h"

namespace array_methods {
bool isFlattenProperty(ASTNode* node);
const Type* element(const Type* type);
std::unique_ptr<Type> arrayOf(const Type* item);
std::unique_ptr<Type> flattened(const Type* type);
llvm::Value* sourceBuffer(ASTNode& source, const Type* type);
llvm::Value* filter(ASTNode& source, ASTNode& predicate);
llvm::Value* flatten(ASTNode& source);
inline constexpr const char* parameter = "$map_item";
}
