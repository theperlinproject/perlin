#pragma once
#include <cstdint>
#include <cstddef>
#include <initializer_list>
#include <span>

namespace perlin::gpu {
    // A single plane of paired, opposite windings (open water). Nothing
    // overlaps in depth, so each winding can retain source order indefinitely.
    template<class Vertices>
    bool SplitFlatSurface(const Vertices& vertices, std::span<const uint32_t> indices,
                          std::span<uint32_t> order, uint32_t base, float& height) {
        if (order.size() < 32 || order.size() % 2 || indices.size() != order.size() * 6)
            return false;
        for (std::size_t i = 0; i < indices.size(); i += 12) {
            // Both windings use the same diagonal. A flipped pair starts
            // at corner one, so match by source corner, not index position.
            const auto bottomBase = indices[i + 6] & ~3u;
            for (unsigned j : {0u, 1u, 2u, 5u}) {
                const auto a = indices[i + j];
                const auto b = bottomBase + ((4u - (a & 3u)) & 3u);
                if ((indices[i + 6 + j] & ~3u) != bottomBase)
                    return false;
                if (a >= vertices.size() || b >= vertices.size())
                    return false;
                const auto& top = vertices[a];
                const auto& bottom = vertices[b];
                if (!i && !j)
                    height = top.y;
                if (top.y != height || bottom.y != height || top.x != bottom.x || top.z != bottom.z ||
                    ((top.normal >> 8) & 255u) != 255u || ((bottom.normal >> 8) & 255u) != 0u)
                    return false;
            }
        }
        for (uint32_t i = 0; i < order.size() / 2; ++i) {
            order[i] = base + 2 * i;
            order[i + order.size() / 2] = base + 2 * i + 1;
        }
        return true;
    }

    constexpr bool SkipUnderside(float distanceSquared, float eye, float height) {
        return distanceSquared >= (24 * 16) * (24 * 16) && eye > height + 0.5f;
    }
}
