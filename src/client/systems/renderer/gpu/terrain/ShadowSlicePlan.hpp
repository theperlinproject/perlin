#pragma once
#include "client/systems/renderer/gpu/terrain/TerrainBounds.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace perlin::gpu {
    // Shadow dispatches address the original slots, including holes. A page
    // may be present in only one of the slices that rebuild a shadow map.
    class ShadowSlicePlan {
        struct Bounds {
            std::array<float, 3> lo{}, hi{};
            uint32_t commands = 0;
            bool finite = true;

            void Include(const auto& block, const auto& run) {
                if (!commands) {
                    lo = {block.lo[0], run.minLo, block.lo[2]};
                    hi = {block.hi[0], run.maxHi, block.hi[2]};
                } else {
                    lo[0] = std::min(lo[0], block.lo[0]);
                    lo[1] = std::min(lo[1], run.minLo);
                    lo[2] = std::min(lo[2], block.lo[2]);
                    hi[0] = std::max(hi[0], block.hi[0]);
                    hi[1] = std::max(hi[1], run.maxHi);
                    hi[2] = std::max(hi[2], block.hi[2]);
                }
                finite &= run.finite;
                commands += std::min(run.commands, UINT32_MAX - commands);
            }
        };
        std::vector<Bounds> bounds;
        uint32_t records = 0, buckets = 0, slices = 0;

    public:
        void Invalidate() {
            slices = 0;
        }

        void Build(const auto& blocks, uint32_t count, uint32_t pages, uint32_t parts) {
            if (slices == parts && records == count && buckets == pages)
                return;
            Invalidate();
            // Keep auxiliary storage bounded for custom render distances.
            if (!count || !pages || !parts || parts > 16 || uint64_t{pages} * parts > 65536)
                return;
            records = count;
            buckets = pages;
            bounds.assign(size_t{pages} * parts, {});
            // Invert floor(count * slice / parts) exactly, even for empty slices.
            const auto part = [&](uint64_t index) {
                return ((index + 1) * parts - 1) / count;
            };
            for (const auto& item : blocks) {
                const auto& block = item.second;
                for (const auto& run : block.runs) {
                    if (!run.count)
                        continue;
                    const uint64_t begin = uint64_t{block.start} + run.offset;
                    const auto end = begin + run.count;
                    if (end > count || run.bucket >= pages || !run.commands)
                        return;
                    // A run crossing a boundary is charged fully to both sides.
                    for (auto i = part(begin); i <= part(end - 1); ++i)
                        bounds[i * pages + run.bucket].Include(block, run);
                }
            }
            slices = parts;
        }

        uint32_t Limit(uint32_t slice, uint32_t bucket, const float (*planes)[4], uint32_t full) const {
            if (slice >= slices || bucket >= buckets)
                return full;
            if (records < slices && uint64_t{records} * slice / slices ==
                                      uint64_t{records} * (slice + 1) / slices)
                return 0;
            const auto& b = bounds[size_t{slice} * buckets + bucket];
            if (!b.commands || (b.finite && OutsideTerrainBounds(b, planes)))
                return 0;
            return std::min(b.commands, full);
        }
    };
}
