#pragma once
#include <algorithm>
#include <cstdint>

namespace perlin {
    // Java 26.3 ChunkTrackingView.isInViewDistance (not the larger tracking/prefetch ring).
    // Use a widened subtraction before abs for negative and extreme world coordinates.
    constexpr bool InJavaViewDistance(int cx, int cz, int x, int z, int radius, int margin = 1) {
        const auto component = [margin](int a, int b) -> int64_t {
            const int64_t d = static_cast<int64_t>(a) - b;
            return std::max<int64_t>(0, (d < 0 ? -d : d) - margin);
        };
        if (radius <= 0)
            return false;
        const int64_t dx = component(x, cx), dz = component(z, cz);
        if (dx >= radius || dz >= radius)
            return false;
        return dx * dx + dz * dz < static_cast<int64_t>(radius) * radius;
    }
    constexpr int EffectiveViewDistance(int requested, int granted) {
        const int local = std::clamp(requested, 2, 128);
        return granted > 0 ? std::min(local, granted) : local;
    }
}
