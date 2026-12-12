#pragma once
#include <cstdint>
#include <limits>

namespace perlin::gpu {
    struct DirectDrawOffsets {
        uint32_t firstIndex;
        int32_t baseVertex;
        uint32_t firstInstance;
        bool valid;
    };

    // Normalize buffer-view offsets only for shaders that consume vertex and
    // instance attributes (not the raw built-in vertex/instance IDs).
    inline DirectDrawOffsets NormalizeDirectDraw(uint64_t vertexOffset, uint32_t vertexStride,
                                                 uint64_t indexOffset, uint32_t indexStride, uint32_t first,
                                                 uint32_t count, uint64_t instanceOffset,
                                                 uint32_t instanceStride, uint32_t instances) noexcept {
        if (!vertexStride || !indexStride || vertexOffset % vertexStride || indexOffset % indexStride ||
            (instanceOffset && (!instanceStride || instanceOffset % instanceStride)))
            return {};
        const uint64_t base = vertexOffset / vertexStride;
        const uint64_t index = indexOffset / indexStride;
        const uint64_t inst = instanceStride ? instanceOffset / instanceStride : 0;
        if (base > INT32_MAX || index > UINT32_MAX - first || count > UINT32_MAX - index - first ||
            inst > UINT32_MAX || instances > UINT32_MAX - inst)
            return {};
        return {static_cast<uint32_t>(index + first), static_cast<int32_t>(base), static_cast<uint32_t>(inst),
                true};
    }
}
