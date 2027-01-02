#pragma once
#include <cmath>
#include <cstddef>
#include <limits>

namespace perlin::gpu {
    // Initial, vendor-neutral crossover heuristics. Explicit GPU overrides
    // keep the compute paths available for profiling on every capable device.
    inline constexpr size_t kCpuTerrainSections = 256;
    inline constexpr size_t kCpuEntityDraws = 512;
    constexpr size_t CpuTerrainLimit(bool alreadyCpu, size_t base = kCpuTerrainSections) {
        return alreadyCpu ? base + base / 2 : base;
    }
    constexpr bool ForceGpuCull(const char* value) {
        return value && *value && !(value[0] == '0' && value[1] == '\0');
    }
    constexpr bool PreferCpuCull(size_t work, size_t threshold, bool forceGpu) {
        return !forceGpu && work <= threshold;
    }

    // Only compare paths near the adapter's crossover. Small streams avoid
    // setup costs and very large streams cannot push unlimited work to the CPU.
    constexpr bool CompareEntityCull(size_t draws, size_t threshold, bool limited) {
        return threshold && draws >= threshold / 2 && draws <= threshold * (limited ? 2u : 4u);
    }

    // Conservative equivalent of ui_cull.slang. Use double intermediates and
    // a rounding margin so cancellation at a frustum plane never drops a
    // visible object compared to the float shader. Invalid bounds stay visible.
    inline bool SphereOutside(const float (&planes)[6][4], const float (&sphere)[4]) {
        if (!(sphere[3] >= 0) || !std::isfinite(sphere[3]))
            return false;
        for (unsigned axis = 0; axis < 3; ++axis)
            if (!std::isfinite(sphere[axis]))
                return false;
        for (const auto& p : planes) {
            const double x = double(p[0]) * sphere[0], y = double(p[1]) * sphere[1];
            const double z = double(p[2]) * sphere[2], w = p[3];
            const double error = 8.0 * std::numeric_limits<float>::epsilon() *
                                 (std::abs(x) + std::abs(y) + std::abs(z) + std::abs(w) + sphere[3]);
            if (std::isfinite(error) &&
                std::abs(x) + std::abs(y) + std::abs(z) + std::abs(w) <= std::numeric_limits<float>::max() &&
                x + y + z + w < -double(sphere[3]) - error)
                return true;
        }
        return false;
    }
}
