#pragma once

#include <memory>
#include <vector>

class ASTNode;
class IfStatementNode;

bool conditionHasPatternTest(ASTNode* condition);
std::unique_ptr<ASTNode> lowerPatternIf(std::unique_ptr<IfStatementNode> node);
void nestLetElse(std::vector<std::unique_ptr<ASTNode>>& statements);
bool lowerSugar(ASTNode* program);
