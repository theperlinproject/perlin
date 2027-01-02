#pragma once
#include "client/systems/renderer/gpu/terrain/FixedVisibility.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace perlin::gpu {

    class GpuChunkCull {
    public:
        static constexpr std::array<RenderLayer, 3> kLayers = {RenderLayer::Solid, RenderLayer::Cutout,
                                                               RenderLayer::CutoutCull};

        struct Bucket {
            uint32_t page, firstCommand, commands;
            int64_t distance;
        };

        bool Init(Gpu& gpu);
        void Shutdown();
        bool Ready() const {
            return ready;
        }
        void RequestTrim() {
            trimRequested = true;
            builtGeneration = ~0ull;
            cacheValid = false;
        }

        bool Prepare(const ChunkMeshStore& meshes, const Frustum& frustum, float camX, float camZ,
                     int cullRadius, bool caveCulling);
        void Record(conduit::command_list& list);
        bool TryRecordAsync();
        void CommitFrame();
        bool PipelineReady() const {
            return ready && gpu->Dev().get_pipeline_status(pipeline) == conduit::pipeline_status::ready;
        }
        bool ReadyForDraw() const {
            return commandsInitialized && !dispatchPending && (cacheValid || graphicsRecorded);
        }
        const std::vector<Bucket>& Buckets(RenderLayer layer) const;
        conduit::buffer_handle Commands() const {
            return commands;
        }
        static bool Handles(RenderLayer layer);

    private:
        struct Params {
            float planes[6][4];
            uint32_t reuseCommandTail, recordBase, reserved[2];
            uint32_t recordCount;
            int32_t cullRadius;
            int32_t cameraChunkX;
            int32_t cameraChunkZ;
        };
        static_assert(sizeof(Params) == 128);
        bool Grow(uint64_t records, bool trim = false);
        bool RecordInternal(conduit::command_list& list);

        Gpu* gpu = nullptr;
        bool ready = false;
        conduit::shader_handle shader;
        conduit::bind_layout_handle bindLayout;
        conduit::pipeline_layout_handle pipelineLayout;
        conduit::pipeline_handle pipeline;
        conduit::buffer_handle recordBuffer, commands;
        conduit::bind_group_handle group;
        uint64_t capacity = 0;
        std::vector<ChunkMeshStore::CullRecord> records, previous;
        std::vector<CullColumn<ChunkMeshStore::Chunk>> ordered;
        std::vector<ChunkMeshStore::CullBucket> layerBuckets;
        std::vector<Bucket> previousBuckets;
        std::vector<uint64_t> builtPages;
        std::array<std::vector<Bucket>, 3> buckets, visibleBuckets;
        std::array<std::vector<FixedVisibility>, 3> visibility;
        CullOrigin origin;
        uint64_t builtGeneration = ~0ull, builtCave = ~0ull;
        bool builtCaveEnabled = false, dispatchPending = false, commandsInitialized = false;
        Params params{}, cachedParams{};
        uint32_t dispatchFirst = 0, dispatchEnd = 0;
        bool cacheValid = false, graphicsRecorded = false, trimRequested = false;
    };
}
