#pragma once
#include <algorithm>
#include <cstdint>

namespace perlin::gpu {
    // Leave 0xffff unused (also safe for backends with strip-cut state).
    inline constexpr uint32_t kLocalQuadCount = 16383;
    inline constexpr uint32_t kLocalIndexCount = kLocalQuadCount * 6;
    inline constexpr uint32_t kOptLocalIndices = 8u;
    constexpr uint32_t LocalRunCount(uint32_t count) noexcept {
        return count / kLocalIndexCount + (count % kLocalIndexCount != 0);
    }
    constexpr uint32_t LocalVertexBase(uint32_t first) noexcept {
        return first / 6 * 4;
    }
    constexpr uint32_t LocalRunLength(uint32_t count) noexcept {
        return std::min(count, kLocalIndexCount);
    }
    // Upper bound for any partition of total indices into at most runs nonempty ranges.
    constexpr uint32_t LocalRunBound(uint32_t total, uint32_t runs) noexcept {
        return total && runs ? runs + (total - 1) / kLocalIndexCount : 0;
    }
}
