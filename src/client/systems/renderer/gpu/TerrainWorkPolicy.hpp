#pragma once
#include <cstdint>
#include <algorithm>

namespace perlin::gpu {
    inline constexpr uint32_t kOptNearFirst = 16u;

    // The pyramid touches roughly one third as many texels as the depth target.
    // Require enough candidate triangles to amortize it on a bandwidth-limited GPU.
    // This is a heuristic, not a measured hardware speedup. Hysteresis avoids
    // oscillating when a few chunks stream in or out near the threshold.
    inline bool TerrainOcclusionWorthwhile(bool unified, bool active, uint64_t candidateIndices,
                                           uint32_t width, uint32_t height) noexcept {
        if (width < 8 || height < 8 || !candidateIndices)
            return false;
        if (!unified)
            return true;
        const uint64_t pixels = uint64_t{width} * height;
        const uint64_t threshold = std::max<uint64_t>(240000, pixels / 3);
        return candidateIndices >= (active ? threshold * 3 / 4 : threshold);
    }
}
