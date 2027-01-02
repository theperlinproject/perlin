#pragma once
#include "client/systems/renderer/gpu/device/GpuCore.hpp"

namespace perlin::gpu::terrain {
    struct Params {
        float planes[6][4];
        float camera[4];
        float clipRow[4][4];
        uint32_t recordCount;
        int32_t cullRadius;
        int32_t cameraChunkX;
        int32_t cameraChunkZ;
        uint32_t hizLevels;
        uint32_t depthWidth;
        uint32_t depthHeight;
        uint32_t options;
        uint32_t hizOffsets[16];
    };
    static_assert(sizeof(Params) == 272, "Params must match CullParams in terrain_cull.slang");

    struct CullPush {
        uint32_t mode, bucketCount, hizValid, chunkCount;
        uint32_t sliceFirst = 0, sliceEnd = 0, pad0 = 0, pad1 = 0;
        float planes[6][4] = {};
    };
    static_assert(sizeof(CullPush) == 128, "CullPush must match PushData in terrain_cull.slang");
    struct ChunkRow {
        uint32_t start, count;
        int32_t chunkX, chunkZ;
        float minX, minY, minZ;
        uint32_t flags;
        float maxX, maxY, maxZ;
        uint32_t pad;
    };
    static_assert(sizeof(ChunkRow) == 48, "ChunkRow must match terrain_cull_graph.hlsl");
    struct HizPush {
        uint32_t srcWidth, srcHeight, dstWidth, dstHeight, srcOffset, fromDepth, outputLevels, paired;
        uint32_t dstOffsets[4];
    };
    static_assert(sizeof(HizPush) == 48);

    constexpr uint32_t kCommandBytes = 5 * sizeof(uint32_t);
    conduit::shader_handle MakeCompute(Gpu& g, const char* name);
    conduit::buffer_handle MakeBuffer(Gpu& g, uint64_t bytes, conduit::buffer_usage usage, uint32_t stride,
                                      const char* name);
    void Drop(Gpu& g, conduit::buffer_handle& b);

}
