#pragma once

#include <z3++.h>
#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace verification {

enum class Query { Feasibility, Counterexample, Dispatch };

struct SolverResult {
    z3::check_result status;
    std::optional<z3::model> model;
    std::string reason;

    bool ruledOut() const { return status == z3::unsat; }
    bool confirmed() const { return status == z3::sat; }
    bool inconclusive() const { return status == z3::unknown; }
};

struct FunctionSolver {
    z3::solver solver;
    size_t backgroundSize = 0;
    explicit FunctionSolver(z3::context& ctx) : solver(ctx, z3::solver::simple{}) {}
};

inline SolverResult solve(const z3::expr& formula, const std::vector<z3::expr>& background,
                          Query query, unsigned timeoutMilliseconds,
                          std::chrono::steady_clock::duration* elapsed, FunctionSolver* shared = nullptr) {
    using Clock = std::chrono::steady_clock;
    if (query == Query::Dispatch) {
        constexpr unsigned limit = 25;
        timeoutMilliseconds = timeoutMilliseconds ? (std::min)(limit, timeoutMilliseconds) : limit;
        elapsed = nullptr;
        shared = nullptr;
    }

    z3::solver solver = shared ? shared->solver : z3::solver(formula.ctx());
    solver.set("timeout", timeoutMilliseconds);
    if (shared) {
        for (; shared->backgroundSize < background.size(); ++shared->backgroundSize)
            solver.add(background[shared->backgroundSize]);
        solver.push();
    }
    solver.add(formula);
    if (!shared) for (const auto& fact : background) solver.add(fact);

    const auto start = elapsed ? Clock::now() : Clock::time_point{};
    const auto status = solver.check();
    if (elapsed) *elapsed += Clock::now() - start;

    SolverResult result{status, std::nullopt, {}};
    if (result.inconclusive()) result.reason = solver.reason_unknown();
    if (query == Query::Counterexample && result.confirmed()) result.model = solver.get_model();
    if (shared) solver.pop();
    return result;
}

}
