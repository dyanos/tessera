#pragma once

#include <memory>
#include <string>
#include <vector>

class ASTNode;
class IfStatementNode;

bool conditionHasPatternTest(ASTNode* condition);
std::unique_ptr<ASTNode> lowerPatternIf(std::unique_ptr<IfStatementNode> node);
void nestLetElse(std::vector<std::unique_ptr<ASTNode>>& statements);
bool isBoundParentField(const std::string& owner, const std::string& field);
bool lowerSugar(ASTNode* program);

bool isMoveOnlyStruct(const std::string& name);
