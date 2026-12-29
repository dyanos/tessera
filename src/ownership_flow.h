#pragma once

#include "checker_rules.h"
#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace checker_rules {
struct BranchFlow {
    bool diverges;
    bool breaks;
    bool fallsThrough;

    bool joinsMoves() const { return !diverges && !breaks; }
};

inline BranchFlow branchFlow(const ASTNode* body, int loopDepth, bool diverges) {
    if (diverges) return {true, false, false};
    if (!loopDepth) return {false, false, true};
    const bool breaks = statementLeavesLoop(body, false);
    return {false, breaks, !breaks && !statementLeavesLoop(body, true)};
}

class LoopEntry {
    struct Binding {
        std::size_t scope;
        std::string name;
    };
    std::vector<Binding> available;

public:
    template<class Scopes>
    LoopEntry(const Scopes& scopes, std::size_t outerScopes) {
        const auto count = std::min(outerScopes, scopes.size());
        for (std::size_t i = 0; i < count; ++i) {
            for (const auto& [name, state] : scopes[i]) {
                if (state.owned && !state.moved) available.push_back({i, name});
            }
        }
    }

    template<class Scopes>
    std::vector<std::string> repeatedMoveErrors(const Scopes& scopes, const ASTNode* body, const char* location) const {
        std::vector<std::string> errors;
        if (available.empty() || statementLeavesLoop(body, false)) return errors;
        for (const auto& [scope, name] : available) {
            if (scope >= scopes.size()) continue;
            const auto binding = scopes[scope].find(name);
            if (binding != scopes[scope].end() && binding->second.moved) {
                errors.push_back("Type error: '" + name + "' is moved inside a " + location +
                                 " and would be moved again on the next iteration");
            }
        }
        return errors;
    }
};
}
