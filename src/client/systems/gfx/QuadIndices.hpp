#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace perlin {
    // Canonical winding used by terrain and ordinary (single-sided) model quads.
    // Supports mapped GPU staging memory without alignment assumptions.
    inline void WriteQuadIndices(void* dst, uint32_t firstQuad, uint32_t endQuad) {
        auto* bytes = static_cast<uint8_t*>(dst);
        for (uint32_t q = firstQuad; q < endQuad; ++q) {
            const uint32_t b = q * 4;
            const uint32_t indices[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
            std::memcpy(bytes + size_t(q) * sizeof(indices), indices, sizeof(indices));
        }
    }

    // Grow only on fallback paths, and initialize only the new suffix.
    inline void GrowQuadIndices(std::vector<uint32_t>& indices, uint32_t indexCount) {
        if (indices.size() >= indexCount)
            return;
        const uint32_t old = static_cast<uint32_t>(indices.size() / 6);
        constexpr uint32_t maxQuads = UINT32_MAX / 6;
        const uint32_t want = std::max(indexCount / 6, std::min(maxQuads, old * 2));
        indices.resize(size_t(want) * 6);
        WriteQuadIndices(indices.data(), old, want);
    }
}
