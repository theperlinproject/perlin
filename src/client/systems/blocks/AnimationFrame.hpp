#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace perlin {
    // Return true only when the visible RGBA payload changes. Keep flipbook
    // interpolation, rounding and the nearly transparent sample rule exact.
    inline bool UpdateAnimationFrame(uint8_t* dst, const uint8_t* current, const uint8_t* next, size_t bytes,
                                     uint64_t ticks, uint64_t subframe) {
        if (subframe == 0 || current == next) {
            if (std::memcmp(dst, current, bytes) == 0)
                return false;
            std::memcpy(dst, current, bytes);
            return true;
        }
        bool changed = false;
        for (size_t i = 0; i < bytes; i += 4) {
            if (current[i + 3] <= 2 || next[i + 3] <= 2) {
                const auto* sample = (current[i + 3] <= 2 ? next : current) + i;
                if (std::memcmp(dst + i, sample, 4) != 0) {
                    std::memcpy(dst + i, sample, 4);
                    changed = true;
                }
                continue;
            }
            for (size_t c = i; c < i + 4; ++c) {
                const auto value = static_cast<uint8_t>(
                    (current[c] * (ticks - subframe) + next[c] * subframe + ticks / 2) / ticks);
                changed |= dst[c] != value;
                dst[c] = value;
            }
        }
        return changed;
    }
}
