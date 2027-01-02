#pragma once
#include "client/systems/renderer/gpu/terrain/TerrainBounds.hpp"
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    // Each block describes consecutive fixed indirect slots, in the original draw-ID order.
    class FixedVisibility {
        static constexpr uint32_t width = 64;
        struct Bounds {
            float lo[3]{}, hi[3]{};
            int32_t minX{}, maxX{}, minZ{}, maxZ{};
            bool empty = true, finite = true, hasLod = false;

            bool Beyond(int x, int z, int radius) const {
                // Match chunk_cull.slang's rounded footprint. Keep mixed LOD
                // groups and radii outside the shader's safe arithmetic range.
                if (hasLod || radius <= 0 || radius > 32767)
                    return false;
                const auto gap = [](int64_t camera, int64_t lo, int64_t hi) {
                    return std::max<int64_t>(0, std::max(lo - camera, camera - hi) - 1);
                };
                const auto dx = gap(x, minX, maxX), dz = gap(z, minZ, maxZ);
                return dx >= radius || dz >= radius || dx * dx + dz * dz >= radius * radius;
            }

            template <class Record> void Add(const Record& record) {
                if (!record.count || (record.flags & 1u))
                    return;
                const float a[]{record.minX, record.minY, record.minZ};
                const float b[]{record.maxX, record.maxY, record.maxZ};
                for (int axis = 0; axis < 3; ++axis) {
                    finite &= std::isfinite(a[axis]) && std::isfinite(b[axis]) && a[axis] <= b[axis];
                    lo[axis] = empty ? a[axis] : std::min(lo[axis], a[axis]);
                    hi[axis] = empty ? b[axis] : std::max(hi[axis], b[axis]);
                }
                hasLod |= (record.flags & 2u) != 0;
                minX = empty ? record.chunkX : std::min(minX, record.chunkX);
                maxX = empty ? record.chunkX : std::max(maxX, record.chunkX);
                minZ = empty ? record.chunkZ : std::min(minZ, record.chunkZ);
                maxZ = empty ? record.chunkZ : std::max(maxZ, record.chunkZ);
                empty = false;
            }
        };
        std::vector<Bounds> blocks;

    public:
        template <class Record> void Build(std::span<const Record> records) {
            blocks.assign((records.size() + width - 1) / width, {});
            for (size_t i = 0; i < records.size(); ++i)
                blocks[i / width].Add(records[i]);
        }

        // Retaining the prefix also preserves shader-visible draw IDs for Java packs.
        uint32_t Prefix(uint32_t count, const float (*planes)[4], int x, int z, int radius) const {
            while (count) {
                const auto last = (count - 1) / width;
                const auto& box = blocks[last];
                if (!box.empty && !box.Beyond(x, z, radius) &&
                    (!box.finite || !OutsideTerrainBounds(box, planes)))
                    break;
                count = last * width;
            }
            return count;
        }
    };
}
