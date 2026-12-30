#pragma once
#include "ForStatementNode.h"

class ForallStatementNode final : public ForStatementNode {
public:
    std::unique_ptr<ASTNode> clone() override {
        return std::make_unique<ForallStatementNode>(*this);
    }
};
