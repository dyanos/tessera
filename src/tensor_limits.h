#pragma once

#include <cstdint>

namespace TensorLimits {
inline constexpr int64_t maxElements = int64_t(1) << 59;
inline constexpr int64_t maxRank = int64_t(1) << 20;
}
