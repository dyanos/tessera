#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct OperatorGroup {
    std::string associativity = "none";
    std::unordered_set<std::string> lower;
};

using OperatorGroups = std::unordered_map<std::string, OperatorGroup>;

inline OperatorGroups builtinOperatorGroups() {
    return {
        {"Shift", {"left", {}}},
        {"Addition", {"left", {"Shift"}}},
        {"Multiplication", {"left", {"Addition"}}}
    };
}

inline bool resolveOperatorGroups(OperatorGroups& groups, std::string& error) {
    for (auto& [name, group] : groups) {
        std::vector<std::string> pending(group.lower.begin(), group.lower.end());
        while (!pending.empty()) {
            auto next = pending.back();
            pending.pop_back();
            if (next == name) {
                error = "Cyclic operator precedence involving " + name;
                return false;
            }
            auto it = groups.find(next);
            if (it == groups.end()) {
                error = "Unknown precedence group " + next;
                return false;
            }
            for (const auto& lower : it->second.lower) {
                if (group.lower.insert(lower).second) pending.push_back(lower);
            }
        }
    }
    return true;
}
