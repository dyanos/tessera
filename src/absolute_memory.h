#pragma once

#include "BlockNode.h"
#include "MethodCallNode.h"
#include "memory_policy.h"
#include <optional>
#include <set>

namespace tessmem {

struct Declaration final : BlockNode {
    Region region;
    std::unique_ptr<ASTNode> clone() override { return std::make_unique<Declaration>(*this); }
};

struct Access final : BlockNode {
    std::string name;
    std::unique_ptr<ASTNode> clone() override { return std::make_unique<Access>(*this); }
};

struct Binding {
    llvm::Value* value = nullptr;
};

struct Operation final : MethodCallNode {
    Region region;
    bool write = false;
    bool pointer = false;
    bool vol = false;
    std::shared_ptr<Binding> binding;
    std::optional<uint64_t> address;
    llvm::Value* codegen() override;
    std::unique_ptr<ASTNode> clone() override {
        auto copy = std::make_unique<Operation>(*this);
        if (type) copy->type = type->clone();
        copy->line = line;
        copy->column = column;
        return copy;
    }
};

struct Compilation {
    std::set<std::string> imports;
    std::set<std::pair<std::string, int>> directImports;
    std::set<std::string> constructors;
    std::filesystem::path binaryDirectory;
    void loadModule(const std::filesystem::path& module, const std::string& text);
    bool enabled = false;
    bool used = false;
    void check(ASTNode* root, const std::string& path, const std::string& triple);
};

extern thread_local Compilation compilation;

}
