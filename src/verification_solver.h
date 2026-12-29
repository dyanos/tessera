#pragma once

#include <z3++.h>
#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

namespace verification {

enum class Query { Feasibility, Counterexample, Dispatch };

struct SolverResult {
    z3::check_result status;
    std::optional<z3::model> model;

    bool ruledOut() const { return status == z3::unsat; }
    bool confirmed() const { return status == z3::sat; }
    bool inconclusive() const { return status == z3::unknown; }
};

inline SolverResult solve(const z3::expr& formula, const std::vector<z3::expr>& background,
                          Query query, unsigned timeoutMilliseconds,
                          std::chrono::steady_clock::duration* elapsed) {
    using Clock = std::chrono::steady_clock;
    if (query == Query::Dispatch) {
        constexpr unsigned limit = 25;
        timeoutMilliseconds = timeoutMilliseconds ? (std::min)(limit, timeoutMilliseconds) : limit;
        elapsed = nullptr;
    }

    z3::solver solver(formula.ctx());
    solver.set("timeout", timeoutMilliseconds);
    solver.add(formula);
    for (const auto& fact : background) solver.add(fact);

    const auto start = elapsed ? Clock::now() : Clock::time_point{};
    const auto status = solver.check();
    if (elapsed) *elapsed += Clock::now() - start;

    SolverResult result{status, std::nullopt};
    if (query == Query::Counterexample && result.confirmed()) result.model = solver.get_model();
    return result;
}

}
