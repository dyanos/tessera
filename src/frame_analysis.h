#pragma once
#include <map>
#include <set>
#include <string>
#include <utility>

class ASTNode;
class FunctionCallNode;
class FunctionDeclarationNode;

namespace frame {
struct Summary {
    const FunctionDeclarationNode* declaration = nullptr;
    size_t argument = 0;
    int read = 0;
    int write = 0;
    int escape = 0;
    int unsupported = 0;
    std::string reason;

    bool preserves() const { return reason.empty() && !escape && !write; }
    const char* status() const;
    void reject(int line, const std::string& why);
};

struct Caller {
    std::set<std::string> locals;
    std::set<std::string> untracked;
    bool unknownStorage = false;
    bool tracks(const std::string& name) const { return !unknownStorage && !untracked.count(name); }
    int unsafeLine = 0;
    std::string reason;
    explicit Caller(FunctionDeclarationNode& function, const std::set<std::string>& objects = {});
};

using Summaries = std::map<std::pair<const FunctionDeclarationNode*, size_t>, Summary>;
using Bindings = std::map<const FunctionCallNode*, const FunctionDeclarationNode*>;
bool isMutableBorrow(ASTNode* node);
const std::string* mutableArgument(ASTNode* node);
void analyze(FunctionDeclarationNode& function, Summaries& summaries, const Bindings& targets, bool recursive);
}
