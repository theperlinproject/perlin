#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    template <std::size_t Layers>
    void BuildActiveTerrainBuckets(std::span<const uint32_t> need, std::span<const uint32_t> cap,
                                   std::array<std::vector<uint32_t>, Layers>& active) {
        static_assert(Layers > 0);
        for (auto& list : active)
            list.clear();
        for (std::size_t b = 0; b < need.size() && b < cap.size(); ++b)
            if (need[b] && cap[b])
                active[b % Layers].push_back(static_cast<uint32_t>(b));
    }
}
