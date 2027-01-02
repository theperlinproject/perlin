#pragma once
#include "client/systems/renderer/gpu/terrain/ShadowSlicePlan.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainFaces.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainWire.hpp"
#include "client/systems/renderer/gpu/terrain/NearStreamGrid.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/terrain/OcclusionTuner.hpp"
#include "client/systems/renderer/gpu/terrain/StaticDepthGrid.hpp"
#include "client/systems/renderer/gpu/terrain/NearStreamPlan.hpp"
#include "client/systems/renderer/gpu/terrain/RecordOrder.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainProbeCache.hpp"

#include <glm/glm.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

namespace perlin::gpu {

    class GpuTerrain {
    public:
        static constexpr std::array<RenderLayer, 3> kLayers = {RenderLayer::Solid, RenderLayer::Cutout,
                                                               RenderLayer::CutoutCull};
        static int LayerSlot(RenderLayer layer);
        static bool Handles(RenderLayer layer) {
            return LayerSlot(layer) >= 0;
        }

        struct Record {
            float minX, minY, minZ;
            uint32_t first;
            float maxX, maxY, maxZ;
            uint32_t bucket;
            uint32_t faces[kFaceGroups];
            uint32_t flags;
            int32_t chunkX, chunkZ;
            uint32_t caveSlot, caveBit;
            float side;
        };
        static_assert(sizeof(Record) == 84);

        struct FrameInput {
            Frustum frustum;
            glm::mat4 clipFromWorld{1.0f};
            float camera[3] = {};
            int cullRadius = 0;
            bool caveCulling = true;
            bool occlusion = false;
            bool faceCull = true;
            // Draw only the faces that show. Needs occlusion.
            bool skipHiddenFaces = false;
            // The depth given to RecordLate grows with the distance, as in shader packs.
            bool forwardDepth = false;
            bool adaptiveOcclusion = false;
            bool probeOcclusion = false;
            bool measureOcclusion = false;
            // Hidden terrain is only skipped once a measurement showed that it pays off.
            bool unprovenOcclusion = false;
            uint32_t depthWidth = 0, depthHeight = 0;
        };

        struct Draw {
            uint32_t page;
            uint64_t commandOffset;
            uint32_t maxDraws;
            uint64_t countOffset;
        };

        struct Stats {
            uint32_t records = 0, liveChunks = 0, recordCapacity = 0, buckets = 0, commandCapacity = 0;
            uint32_t uploadedRecords = 0, rebuiltChunks = 0, hizDispatches = 0, hizGroupBuilds = 0;
            bool occlusion = false;
        };

        bool Init(Gpu& gpu, ChunkMeshStore& meshes);
        void Shutdown();
        bool Ready() const {
            return ready;
        }
        void RequestTrim() {
            trimRequested = true;
            cacheValid = false;
            occlusionProbe.Reset();
        }

        bool Prepare(const FrameInput& in);
        void SkipSelection();
        void ResetOcclusionTiming() {
            occlusionTuner.CancelTrial();
        }
        OcclusionSample TimingSample() const {
            return occlusionTuner.Sample();
        }
        bool OcclusionTrialBusy() const {
            return occlusionTuner.Busy();
        }
        bool OcclusionUndecided() const {
            return occlusionTuner.Undecided();
        }
        void ObserveTiming(OcclusionTiming t) {
            occlusionTuner.Observe(t);
        }
        void RecordEarly(conduit::command_list& list);
        bool SkippingHiddenFaces() const {
            return skippingFaces;
        }
        const TerrainFaces& Faces() const {
            return faces;
        }
        // The exact transform of the terrain draws, before RecordEarly.
        void SetFaceView(const glm::mat4& clipFromRelative, glm::vec3 camera, glm::vec3 cameraRest) {
            faceView.clipFromRelative = clipFromRelative;
            faceView.camera = camera;
            faceView.cameraRest = cameraRest;
        }
        bool TryRecordEarlyAsync();
        void CommitFrame();
        bool ReusedEarly() const {
            return reusedEarly;
        }
        void RecordLate(conduit::command_list& list, conduit::texture_handle depth);
        const StaticDepthGrid* PrepareDepthProbe(Gpu& device, const glm::mat4& clip, glm::vec3 origin,
                                                 uint32_t width, uint32_t height, uint64_t sceneEpoch,
                                                 uint64_t coverageEpoch, bool includesCutout,
                                                 std::span<const uint16_t> changingTextures);
        bool WantsDepthProbe() const;
        void RecordVisibilityProbe(conduit::command_list& list, conduit::texture_handle ids,
                                   conduit::texture_handle depth, uint32_t pages, uint32_t pageWords);
        void ResetDepthProbe();
        bool Occluding() const {
            return occluding;
        }
        std::pair<uint32_t, uint32_t> DepthSize() const {
            return {depthW, depthH};
        }
        bool LocalIndices() const {
            return localIndices;
        }
        bool NearFirst() const {
            return nearFirst;
        }
        bool UsingWorkGraph() const {
            return static_cast<bool>(graphPipeline);
        }

        // With SkippingHiddenFaces these are one draw each, out of Faces().
        void Draws(RenderLayer layer, bool late, std::vector<Draw>& out) const;

        void CullShadows(const float planes[6][4], uint32_t slice, uint32_t slices);
        bool ShadowsPending() const {
            return shadowPending;
        }
        void ShadowDraws(RenderLayer layer, std::vector<Draw>& out) const;
        conduit::buffer_handle ShadowCommands() const {
            return commandsShadow;
        }
        conduit::buffer_handle Commands(bool late) const {
            return late ? commandsLate : commandsEarly;
        }
        conduit::buffer_handle Counts() const {
            return counts;
        }
        bool BuiltPairedHiz() const {
            return hizPaired && stats.hizDispatches != 0;
        }
        const Stats& GetStats() const {
            return stats;
        }
        const Record* RecordData() const {
            return mirror.data();
        }
        struct DebugView {
            const void* params = nullptr;
            std::vector<uint32_t> buckets;
            const std::vector<uint32_t>* caveBits = nullptr;
            std::span<const uint32_t> recordOrder;
            uint32_t bucketCount = 0, commandCapacity = 0, hizLevels = 0;
            std::array<uint32_t, 16> hizOffsets{};
        };
        DebugView Debug() const {
            DebugView d;
            d.params = paramMaps.empty() ? nullptr : paramMaps[frameSlot];
            for (uint32_t b = 0; b < bucketCount; b++) {
                d.buckets.push_back(bucketBase[b]);
                d.buckets.push_back(bucketCap[b]);
            }
            d.caveBits = &caveBits;
            d.recordOrder = recordOrder.Indices();
            d.bucketCount = bucketCount;
            d.commandCapacity = commandCapacity;
            d.hizLevels = hizLevels;
            d.hizOffsets = hizOffsets;
            return d;
        }
        uint32_t RecordCount() const {
            return highWater;
        }

        struct Reference {
            uint64_t indices = 0;
            uint32_t commands = 0, sections = 0;
        };
        Reference RunReference(const FrameInput& in, bool faces, bool countCommands = true) const;

        static uint32_t VisibleFaces(const Record& r, const float camera[3], float margin);
        static uint32_t Runs(const Record& r, uint32_t mask, uint32_t first[4], uint32_t count[4]);

    private:
        static_assert(kLayers.size() == std::tuple_size_v<decltype(RecordBlock::runs)>);
        struct Entry : RecordBlock {
            uint32_t caveSlot = ~0u;
            // Valid after SyncChunks until the store changes again.
            const ChunkMeshStore::Chunk* chunk = nullptr;
        };
        struct Key {
            int64_t key;
            bool lod;
            bool operator==(const Key& o) const {
                return key == o.key && lod == o.lod;
            }
        };
        struct KeyHash {
            size_t operator()(const Key& k) const {
                return std::hash<int64_t>()(k.key) ^ (k.lod ? 0x9e3779b97f4a7c15ull : 0);
            }
        };

        bool CreatePipelines();
        bool CreateHizPipeline();
        bool TryHizPipeline(bool gather);
        void ReleaseHizPipeline();
        bool RecordHiz(conduit::command_list& list, conduit::texture_handle depth, uint32_t levels);
        void TryWorkGraph();
        void UploadChunkTable();
        bool EnsureRecordCapacity(uint32_t records, bool trim = false);
        bool EnsureBuckets(uint32_t bucketCount);
        bool EnsureCaveCapacity(uint32_t slots, bool trim = false);
        bool EnsureHiz(uint32_t w, uint32_t h);
        void ReleaseHizGroup();
        conduit::bind_group_handle HizGroup(conduit::texture_handle depth);
        void RebuildGroups();
        void SyncChunks();
        void BuildRecords(const ChunkMeshStore::Chunk& g, bool lod, uint32_t caveSlot,
                          std::vector<Record>& out) const;
        uint32_t AllocBlock(uint32_t size);
        void FreeBlock(const RecordBlock& block, bool replacing);
        void Release(const Key& key, bool replacing = false);
        void Place(const Key& key, const ChunkMeshStore::Chunk& g, bool replace = false);
        void UploadRange(uint32_t first, uint32_t count);
        bool UploadOrder(const float (&camera)[3], bool edited);
        void Layout();
        void UploadCave();
        void FullResync();
        void CompactRecords();
        bool PrepareFaces();

        Gpu* gpu = nullptr;
        ChunkMeshStore* meshes = nullptr;
        bool ready = false;

        conduit::shader_handle cullShader, hizShader;
        conduit::bind_layout_handle cullLayout, hizLayout;
        conduit::pipeline_layout_handle cullPipelineLayout, hizPipelineLayout;
        conduit::pipeline_handle cullPipeline, hizPipeline, graphPipeline;
        conduit::buffer_handle chunkTable;
        uint32_t chunkTableCapacity = 0, chunkRows = 0;
        bool chunkTableDirty = true;
        bool tilesValid = false;
        std::vector<std::array<uint32_t, 12>> previousTiles, previousChunks;

        conduit::buffer_handle recordBuffer, visibility, bucketBuffer, caveBuffer, commandsEarly,
            commandsLate, counts, hiz, commandsShadow, orderBuffer, lateDispatch;
        bool compactLate = false, dispatchInitialized = false, hasWorklist = false;
        bool shadowPending = false;
        ShadowSlicePlan shadowPlan;
        uint32_t shadowSlice = 0;
        float shadowPlanes[6][4] = {};
        uint32_t shadowFirst = 0, shadowEnd = 0;
        std::vector<conduit::buffer_handle> paramBuffers;
        std::vector<uint8_t*> paramMaps;
        std::vector<conduit::bind_group_handle> groups;
        bool groupsDirty = true;

        uint32_t recordCapacity = 0, bucketCapacity = 0, caveCapacity = 0, commandCapacity = 0;
        conduit::bind_group_handle hizGroup;
        bool hizGather = false, hizPaired = false, hizFused = false, forwardDepth = false;
        conduit::texture_handle hizGroupDepth;
        uint64_t hizGroupTextureEpoch = 0;
        uint32_t hizW = 0, hizH = 0, hizLevels = 0;
        std::array<uint32_t, 16> hizOffsets{};
        uint32_t hizFloats = 0;

        std::vector<Record> mirror;
        NearStreamPlan nearPlan;
        RecordOrder recordOrder;
        NearStreamGrid<RecordBlock> nearGrid;
        uint32_t highWater = 0, liveRecords = 0;
        bool trimRequested = false;
        std::unordered_map<uint32_t, std::vector<uint32_t>> freeBlocks;
        std::unordered_map<Key, Entry, KeyHash> entries;
        std::vector<uint32_t> caveFree;
        uint32_t caveHigh = 0;
        std::vector<uint32_t> caveBits, caveUploaded;
        // Valid between SyncChunks and the next mesh mutation. A null slot is free.
        std::vector<const ChunkMeshStore::Chunk*> caveColumns;
        uint64_t caveBuilt = ~0ull;
        bool cavePending = false;
        bool resync = true;
        std::vector<std::pair<uint32_t, uint32_t>> dirtyRanges;

        uint32_t bucketCount = 0;
        std::vector<uint32_t> bucketNeed, bucketBase, bucketCap;
        std::vector<std::array<uint32_t, 2>> bucketTable, bucketUploaded;
        std::array<std::vector<uint32_t>, kLayers.size()> activeBuckets;
        bool layoutDirty = true;

        TerrainFaces faces;
        TerrainFaces::View faceView;
        enum class FaceSetup { Untried, Ready, Failed };
        FaceSetup faceSetup = FaceSetup::Untried;
        bool skippingFaces = false, countFaces = true;
        std::vector<uint32_t> bucketFaces;
        bool prepared = false, occluding = false, localIndices = false, nearFirst = false;
        bool occlusionActive = false, occlusionReported = false;
        bool heuristicOcclusion = false;
        OcclusionTuner occlusionTuner;
        StaticDepthGrid depthProbe;
        bool CreateDepthCellsPipeline();
        bool RecordDepthCells(conduit::command_list& list, conduit::texture_handle depth);
        bool CreateVisibilityMaskPipeline();
        bool RecordVisibilityMask(conduit::command_list& list, conduit::texture_handle ids, uint32_t pages,
                                  uint32_t pageWords);
        conduit::shader_handle probeShader{};
        conduit::bind_layout_handle probeLayout{}, probeTextureLayout{};
        conduit::pipeline_layout_handle probePipelineLayout{};
        conduit::pipeline_handle probePipeline{};
        conduit::buffer_handle probeCells{};
        conduit::buffer_handle probeReadback{}, probeIdReadback{};
        conduit::shader_handle probeMaskShader{};
        conduit::bind_layout_handle probeMaskLayout{}, probeMaskTextureLayout{};
        conduit::pipeline_layout_handle probeMaskPipelineLayout{};
        conduit::pipeline_handle probeMaskPipeline{};
        conduit::buffer_handle probeMaskBuffer{}, probeMaskReadback{};
        uint32_t probeMaskWords = 0, probeMaskPages = 0;
        bool probeMaskAttempted = false;
        uint64_t probeSceneEpoch = 0, probeCoverageEpoch = 0, probeSubmitted = 0;
        std::chrono::steady_clock::time_point probeQuietSince{};
        uint32_t probeStableFrames = 0, probeRowBytes = 0;
        bool probeResultObsolete = false, probeCompute = false, probePipelineAttempted = false;
        struct CullCacheKey {
            std::array<uint8_t, 272> params{};
            uint64_t meshEpoch = 0, caveEpoch = 0;
            conduit::buffer_handle commands, count;
            uint32_t buckets = 0;
            bool operator==(const CullCacheKey&) const = default;
        };
        CullCacheKey currentCull{}, cachedCull{};
        struct SlotConstants {
            decltype(CullCacheKey::params) bytes{};
            bool valid = false;
        };
        std::vector<SlotConstants> slotConstants;
        bool cacheValid = false, reusedEarly = false, earlyRecorded = false;
        uint64_t candidateIndices = 0;
        bool usingSecondaryProbe = false;
        TerrainProbeCache occlusionProbe;
        uint32_t frameSlot = 0;
        uint32_t depthW = 0, depthH = 0;
        std::vector<ChunkMeshStore::Change> changes;
        Stats stats;
    };
}
