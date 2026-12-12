#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>

namespace perlin::gpu {
    inline bool TerrainMemoryPressure(bool previous, bool valid, uint64_t budget, uint64_t usage) {
        if (!valid || !budget)
            return false;
        // Enter at 90%, leave at 80%. No overflowing multiplication.
        return previous ? usage >= budget - budget / 5 : usage >= budget - budget / 10;
    }
    // Keep one warm page in normal play; memory pressure and explicit trim
    // may release it too. Occupied pages can never be reclaimed by this path.
    inline bool TerrainPageReclaimable(bool unused, std::size_t liveCount, bool trim, bool pressure,
                                       bool retiring) {
        return unused && (liveCount > 1 || trim || pressure || retiring);
    }
    inline unsigned TerrainIdleFrames(bool trim, bool pressure, unsigned inFlight) {
        return trim || pressure ? std::max(8u, inFlight + 2u) : 600u;
    }
}
