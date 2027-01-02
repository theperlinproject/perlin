#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>

namespace perlin::gpu {
    // Limit individual committed allocations on shared-memory D3D12 adapters.
    constexpr uint64_t SharedTerrainPageBytes(uint64_t requested) {
        return std::min<uint64_t>(requested, 16ull << 20);
    }

    constexpr uint32_t SharedTerrainPatternQuads(uint32_t minimumStride) {
        if (!minimumStride)
            return 0;
        const auto vertices = SharedTerrainPageBytes(UINT64_MAX) / minimumStride;
        return static_cast<uint32_t>(((vertices / 4) + 4095) & ~uint64_t{4095});
    }

    constexpr bool TerrainPrefetchBudget(bool valid, uint64_t budget, uint64_t usage) {
        return valid && budget > usage && budget - usage >= (96ull << 20) && usage < budget - budget / 5;
    }

    constexpr uint64_t PatternCapacity(uint64_t want, uint64_t reserved, bool pressure, bool sharedD3D) {
        // Reserve space for a typical shared page once. Only stage the occupied prefix.
        constexpr uint64_t eightMiB = (8ull << 20) / (6 * sizeof(uint32_t));
        const uint64_t spare = pressure ? 0 : std::min<uint64_t>(want, 344064);
        uint64_t normal = std::min(reserved, want + spare);
        // Another growth would write everything again for the last eighth.
        if (!pressure && reserved - normal <= reserved / 8)
            normal = reserved;
        return sharedD3D && !pressure ? std::max(normal, std::min(reserved, eightMiB)) : normal;
    }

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

namespace perlin::gpu::upload {
    // Most frame-ring slices have power-of-two alignment. Vertex strides
    // and compressed texture offsets can still require general rounding.
    constexpr uint64_t AlignUp(uint64_t value, uint64_t alignment) noexcept {
        if (alignment <= 1)
            return value;
        const uint64_t mask = alignment - 1;
        if (!(alignment & mask))
            return (value + mask) & ~mask;
        return (value + mask) / alignment * alignment;
    }

    // Keep modest updates on the graphics list on shared-memory D3D12.
    // Migrating live resources requires a graphics release, copy queue wait,
    // and graphics reacquire. Fresh buffers can still transfer independently.
    constexpr bool InlineLiveBatch(bool sharedD3D, bool release, uint64_t bytes) {
        return sharedD3D && release && bytes < (2ull << 20);
    }

    // New textures that the copy queue of an Intel chip filled showed as flat colours.
    constexpr bool CopyQueueTakesTextures(bool sharedD3D) {
        return !sharedD3D;
    }

    // Both copy paths use the same fenced slot. Grow in steps during
    // streaming, bounding spare memory to 4 MiB per slot.
    constexpr uint64_t TransferCapacity(uint64_t needed, uint64_t previous, uint64_t limit) {
        constexpr uint64_t mib = 1ull << 20;
        const auto grow = previous + std::min(previous / 2, 4 * mib);
        const auto target = std::max({needed, grow, 2 * mib});
        return std::min(limit, ((target + mib - 1) / mib) * mib);
    }
}
