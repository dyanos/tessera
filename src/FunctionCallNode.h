#pragma once
#include "ast.h"
#include "tensor_shape.h"
#include "call_resolution.h"
#include <optional>

class FunctionCallNode : public ASTNode {
public:
    FunctionCallNode() {
        this->nodeType = ASTNodeType::FUNCTION_CALL;
        this->functionName = "";
    }
    FunctionCallNode(const FunctionCallNode& other) {
        mandatory = other.mandatory;
        line = other.line;
        column = other.column;
        viewReduction = other.viewReduction;
        this->axisChecks = other.axisChecks;
        this->nodeType = other.nodeType;
        this->functionName = other.functionName;
        for (const auto& arg : other.arguments) {
            this->arguments.push_back(arg ? arg->clone() : nullptr);
        }
        for (const auto& t : other.explicitTypeArgs) {
            this->explicitTypeArgs.push_back(t ? t->clone() : nullptr);
        }
	}
    FunctionCallNode& operator=(const FunctionCallNode& other) {
        if (this != &other) {
            resolution.reset();
            type.reset();
            mandatory = other.mandatory;
            line = other.line;
            column = other.column;
            viewReduction = other.viewReduction;
            this->axisChecks = other.axisChecks;
            this->nodeType = other.nodeType;
            this->functionName = other.functionName;
            this->arguments.clear();
            this->arguments.reserve(other.arguments.size());
            for (const auto& arg : other.arguments) {
                this->arguments.push_back(arg ? arg->clone() : nullptr);
            }
            this->explicitTypeArgs.clear();
            for (const auto& t : other.explicitTypeArgs) {
                this->explicitTypeArgs.push_back(t ? t->clone() : nullptr);
            }
        }
        return *this;
    }

    std::optional<call_resolution::Resolution> resolution;
    bool viewReduction = false;
    std::string functionName;
    std::vector<std::unique_ptr<ASTNode>> arguments;
    std::vector<std::unique_ptr<Type>> explicitTypeArgs;  // e.g. identity<Int>(42)
    std::vector<TensorShape::AxisCheck> axisChecks;

    const call_resolution::Builtin& builtin() const {
        return resolution ? resolution->builtin : call_resolution::builtin(functionName);
    }

    void accept(ASTVisitor& visitor) override;
    llvm::Value* codegen() override;
    std::unique_ptr<Type> getType() override;
    std::unique_ptr<ASTNode> clone() override {
		return std::make_unique<FunctionCallNode>(*this);
    }
};

class PipelineCallNode final : public FunctionCallNode {
public:
    std::unique_ptr<ASTNode> method;

    PipelineCallNode() = default;
    PipelineCallNode(const PipelineCallNode& other) : FunctionCallNode(other) {}

    std::unique_ptr<Type> getType() override {
        return method ? method->getType() : FunctionCallNode::getType();
    }

    std::unique_ptr<ASTNode> clone() override {
        if (method) return method->clone();
        return std::make_unique<PipelineCallNode>(*this);
    }
};
