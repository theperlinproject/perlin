#pragma once

#include "client/systems/renderer/gpu/TerrainVertexPacking.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace perlin::gpu {
    // Terrain uses one shared 0,1,2,0,2,3 index pattern. Preserve the
    // tessellator's chosen diagonal by gathering 0,1,2,5 from each source
    // index sextet, rather than allocating an intermediate vertex-order array.
    inline std::array<uint32_t, 4> QuadSources(const uint32_t* q, uint32_t limit) noexcept {
        return {std::min(q[0], limit - 1), std::min(q[1], limit - 1), std::min(q[2], limit - 1),
                std::min(q[5], limit - 1)};
    }

    inline void GatherTerrainBytes(uint8_t* dst, const uint8_t* src, uint32_t limit,
                                   std::span<const uint32_t> indices, size_t srcStride, size_t dstStride) {
        if (!limit || !dstStride)
            return;
        for (size_t i = 0; i + 5 < indices.size();) {
            const auto q = QuadSources(indices.data() + i, limit);
            // Adjacent ordinary quads can share a single bulk copy when the
            // layouts match. A diagonal flip, gap or invalid source ends a run.
            if (srcStride == dstStride && q[1] == q[0] + 1 && q[2] == q[0] + 2 && q[3] == q[0] + 3) {
                size_t end = i + 6;
                uint64_t nextVertex = uint64_t{q[3]} + 1;
                while (end + 5 < indices.size() && nextVertex + 3 < limit) {
                    const uint32_t* next = indices.data() + end;
                    if (next[0] != nextVertex || next[1] != nextVertex + 1 || next[2] != nextVertex + 2 ||
                        next[5] != nextVertex + 3)
                        break;
                    nextVertex += 4;
                    end += 6;
                }
                const size_t bytes = ((end - i) / 6) * 4 * dstStride;
                std::memcpy(dst, src + size_t{q[0]} * srcStride, bytes);
                dst += bytes;
                i = end;
            } else {
                for (uint32_t v : q) {
                    std::memcpy(dst, src + size_t{v} * srcStride, dstStride);
                    dst += dstStride;
                }
                i += 6;
            }
        }
    }

    inline void GatherTerrainVertices(uint8_t* dst, std::span<const Vertex> vertices,
                                      std::span<const uint32_t> indices, uint32_t stride, bool half,
                                      bool halfPosition = false) {
        const auto limit = static_cast<uint32_t>(vertices.size());
        if (!limit)
            return;
        if (halfPosition) {
            for (size_t i = 0; i + 5 < indices.size(); i += 6)
                for (uint32_t v : QuadSources(indices.data() + i, limit)) {
                    PackValidatedHalfPosition(vertices[v], dst);
                    dst += stride;
                }
        } else if (half) {
            for (size_t i = 0; i + 5 < indices.size(); i += 6)
                for (uint32_t v : QuadSources(indices.data() + i, limit)) {
                    PackValidatedHalfUv(vertices[v], dst);
                    dst += stride;
                }
        } else {
            const auto* src = reinterpret_cast<const uint8_t*>(vertices.data());
            if (stride == sizeof(Vertex))
                GatherTerrainBytes(dst, src, limit, indices, sizeof(Vertex), sizeof(Vertex));
            else if (stride == offsetof(Vertex, normal))
                GatherTerrainBytes(dst, src, limit, indices, sizeof(Vertex), offsetof(Vertex, normal));
            else
                GatherTerrainBytes(dst, src, limit, indices, sizeof(Vertex), stride);
        }
    }
}
