#pragma once

#include "tensor_limits.h"
#include <z3++.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace verification {
using Axes = std::vector<z3::expr>;

struct ShapeUnsupported {
    std::string reason;
};

inline z3::expr extentEquality(const z3::expr& left, const z3::expr& right) {
    auto equality = left == right;
    const auto& target = left.is_numeral() ? left : right;
    const auto& product = left.is_numeral() ? right : left;
    int64_t value;
    if (!target.is_int() || !target.is_numeral() || !target.is_numeral_i64(value) || value <= 0 ||
        !product.is_app() || product.decl().decl_kind() != Z3_OP_MUL) return equality;
    for (unsigned i = 0; i < product.num_args(); ++i) {
        const auto factor = product.arg(i);
        equality = equality && -target <= factor && factor <= target;
    }
    return equality;
}

struct SliceAxis {
    bool slice;
    std::optional<z3::expr> start;
    std::optional<z3::expr> end;
    std::optional<z3::expr> step;
};

struct TensorRules {
    z3::context& ctx;
    bool experimental;
    std::function<void(const z3::expr&, const std::string&)> require;
    std::function<bool(const z3::expr&)> sufficient;

    void optIn(const std::string& operation) const {
        if (!experimental) throw ShapeUnsupported{operation + " requires --experimental-verify-shapes"};
    }

    z3::expr count(const Axes& axes) const {
        auto result = ctx.int_val(1);
        for (const auto& axis : axes)
            result = result * (axis.is_bv() ? z3::bv2int(axis, true) : axis);
        return result;
    }

    void allocation(const Axes& axes, const std::string& op) const {
        if (axes.size() > TensorLimits::maxRank) {
            require(ctx.bool_val(false), op + " rank exceeds the allocation limit");
            return;
        }
        const auto variables = std::count_if(axes.begin(), axes.end(), [](const auto& x) { return !x.is_numeral(); });
        if (variables > 1 && !experimental) {
            if (axes.size() == 2) {
                const auto& a = axes[0];
                const auto& b = axes[1];
                const auto small = [](const z3::expr& x, const z3::expr& y) {
                    static_assert((int64_t(1) << 29) * (int64_t(1) << 30) <= TensorLimits::maxElements);
                    return x <= (1 << 29) && y <= (1 << 30);
                };
                if (sufficient(a == 0 || b == 0 || small(a, b) || small(b, a))) return;
            }
            optIn(op + " symbolic allocation size");
        }
        require(count(axes) <= ctx.int_val(TensorLimits::maxElements), op + " element count may exceed the allocation limit");
    }

    Axes matmul(const Axes& left, const Axes& right) const {
        if (left.size() != 2 || right.size() != 2) {
            require(ctx.bool_val(false), "matmul requires rank 2 for both operands");
            return {};
        }
        require(left[1] == right[0], "matmul inner dimensions may differ");
        Axes result{left[0], right[1]};
        allocation(result, "matmul");
        return result;
    }

    Axes elementwise(const Axes& left, const Axes& right, bool broadcast) const {
        auto matches = [&](const Axes& large, const Axes& small, size_t offset) {
            auto same = ctx.bool_val(true);
            for (size_t i = 0; i < small.size(); ++i) same = same && large[i + offset] == small[i];
            return same;
        };
        if (!broadcast) {
            require(left.size() == right.size() ? matches(left, right, 0) : ctx.bool_val(false),
                    "elementwise operands may have different shapes");
            return left;
        }
        optIn("broadcast");
        const bool reverse = right.size() > left.size();
        const auto& large = reverse ? right : left;
        const auto& small = reverse ? left : right;
        require(matches(large, small, 0) || matches(large, small, large.size() - small.size()),
                "broadcast requires a matching prefix or suffix");
        return large;
    }

    Axes addAxis(const Axes& matrix, const Axes& bias, size_t axis) const {
        if (matrix.size() != 2 || bias.size() != 1 || axis > 1)
            require(ctx.bool_val(false), "addAxis expects a matrix, vector and axis 0 or 1");
        else require(matrix[axis] == bias[0], "addAxis bias length may not match the selected axis");
        return matrix;
    }

    Axes reshape(const Axes& source, const Axes& target) const {
        if (std::count_if(source.begin(), source.end(), [](const auto& x) { return !x.is_numeral(); }) > 1)
            optIn("symbolic reshape");
        require(count(source) == count(target), "reshape may change the element count");
        return target;
    }

    Axes slice(const Axes& source, const std::vector<SliceAxis>& selectors) const {
        if (selectors.size() > source.size()) throw ShapeUnsupported{"too many slice axes"};
        Axes output;
        for (size_t i = 0; i < source.size(); ++i) {
            const auto& dim = source[i];
            if (i >= selectors.size()) {
                output.push_back(dim);
                continue;
            }
            const auto& spec = selectors[i];
            const auto start = spec.start.value_or(dim.is_bv() ? ctx.bv_val(0, 64) : ctx.int_val(0));
            if (!spec.slice) {
                require(start >= 0 && start < dim, "slice index may be out of bounds");
                continue;
            }
            const auto end = spec.end.value_or(dim);
            require(start >= 0 && start <= end && end <= dim, "slice bounds may be invalid");
            const auto span = end - start;
            if (!spec.step || (*spec.step == 1).simplify().is_true()) {
                output.push_back(span);
                continue;
            }
            optIn("strided slice");
            const auto& step = *spec.step;
            require(step >= 1, "slice step must be positive");
            const auto numerator = span + (step - 1);
            output.push_back(dim.is_bv() ? z3::udiv(numerator, step) : numerator / step);
        }
        return output;
    }
};
}
