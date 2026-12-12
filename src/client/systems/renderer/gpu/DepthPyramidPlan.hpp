#pragma once
#include <array>
#include <cstdint>
#include <limits>

namespace perlin::gpu {
    struct DepthPyramidPlan {
        std::array<uint32_t, 16> offsets{};
        uint32_t levels = 0, floats = 0;
        static bool Build(uint32_t width, uint32_t height, uint64_t maxBytes, DepthPyramidPlan& out) {
            if (!width || !height)
                return false;
            DepthPyramidPlan p;
            uint64_t total = 0;
            uint64_t w = (uint64_t{width} + 1) / 2, h = (uint64_t{height} + 1) / 2;
            while (p.levels < p.offsets.size()) {
                const uint64_t count = w * h;
                if (count > std::numeric_limits<uint32_t>::max() - total ||
                    total + count > maxBytes / sizeof(float))
                    return false;
                p.offsets[p.levels++] = static_cast<uint32_t>(total);
                total += count;
                if (w == 1 && h == 1) {
                    p.floats = static_cast<uint32_t>(total);
                    out = p;
                    return true;
                }
                w = (w + 1) / 2;
                h = (h + 1) / 2;
            }
            return false; // cannot describe every mip with the shader's 16 offsets
        }
    };
}
