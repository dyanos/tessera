#pragma once

#include "tensor_shape.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class ASTNode;
class FunctionDeclarationNode;
class FunctionCallNode;

namespace dispatch {
struct Guard {
    size_t argument;
    std::string op;
    int32_t value;
};

struct Decision {
    std::string name;
    std::optional<Guard> guard;
};

struct Options {
    bool disabled = false;
    bool experimental = false;
    bool runtime = false;
    bool trace = false;
};

struct Query {
    FunctionDeclarationNode* candidate;
    size_t conditions;
    bool seen = false;
    bool proven = true;
};

Options& options();
bool prepare(ASTNode* root, const std::string& features);
void bind(FunctionCallNode& call, const FunctionDeclarationNode* target, const TensorShape::CallConstraints* axes = nullptr);
bool needsVerification();
bool mandatory();
bool participating(const FunctionDeclarationNode* fn);
std::vector<const FunctionDeclarationNode*> alternatives(const FunctionCallNode* call);
std::vector<Query>* queries(FunctionCallNode& call);
bool finish(bool proofsValid = true);
const Decision* decision(const FunctionCallNode* call);
}
