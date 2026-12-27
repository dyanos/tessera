#pragma once

#include "macro_expander.h"

class ASTNode;

namespace macros::detail {
bool describeStruct(const ASTNode* declaration, StructFields& fields);
void insertMembers(std::vector<Token>& item, const std::vector<Token>& members, const Token& callSite);
}
