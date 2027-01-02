#pragma once
#include "client/systems/renderer/gpu/terrain/RegionMasks.hpp"
#include "client/systems/renderer/gpu/terrain/FixedCullPlan.hpp"
#include "client/systems/renderer/gpu/terrain/SectionSelection.hpp"
#include <array>
#include <memory>
#include <future>
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/terrain/CaveTraversal.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/terrain/TranslucentSort.hpp"
#include "client/systems/renderer/gpu/terrain/DistantTerrainOrder.hpp"

#include <functional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::gpu {

    struct StaticDepthGrid;

    class ChunkMeshStore {
    public:
        struct BoundedTerrainRun {
            std::array<float, 3> lo, hi;
            uint32_t first = 0, count = 0;
        };
        static constexpr std::array kBoundedLayers{RenderLayer::Solid, RenderLayer::Cutout,
                                                   RenderLayer::CutoutCull};
        struct Section {
            float minY, maxY;
            int sy = 0;
            std::array<uint32_t, kRenderLayerCount> start{};
            std::array<uint32_t, kRenderLayerCount> count{};
            bool split = false;
            std::array<std::array<uint32_t, kFaceGroups>, kSplitLayers> faces{};
            uint8_t validFaceSplits = 0xffu;
            uint64_t revision = 0;
        };
        // Only the Metal depth grid uses these per-section bounds.
        struct SectionDepth {
            std::array<uint32_t, 3> boundsFirst{}, boundsCount{};
            glm::vec3 depthMin{}, depthMax{};
            bool depthBounds = false;
        };
        struct SortCache {
            struct Range {
                uint32_t quad, quads;
            };
            uint32_t stride = sizeof(Vertex);
            std::unique_ptr<uint8_t[]> vertices;
            std::unique_ptr<uint8_t[]> ext;
            std::unique_ptr<float[]> centers;
            // Source vertices and centres stay in their original order.
            std::vector<uint32_t> order;
            std::vector<Range> ranges;
            struct Bounds {
                glm::vec3 lo, hi;
            };
            std::vector<Bounds> quadBounds;
            bool boundsOrderReliable = true;
            bool flatSurface = false;
            float surfaceY = 0;
            std::array<uint32_t, 2> layerQuads{};
            std::array<uint32_t, 2> firstVertex{};
            float x = 1e30f, y = 1e30f, z = 1e30f;
        };
        struct Chunk {
            int page = -1;
            std::shared_ptr<SortCache> sort;
            uint32_t vOff = 0, vCount = 0;
            std::array<uint32_t, kRenderLayerCount> iOff{};
            std::array<uint32_t, kRenderLayerCount> layerCount{};
            std::vector<Section> sections;
            // Every section while a plugin hides some of them; empty otherwise.
            std::vector<Section> allSections;
            std::vector<SectionDepth> sectionDepth;
            const SectionDepth* DepthOf(const Section& section) const {
                if (sectionDepth.empty())
                    return nullptr;
                return &sectionDepth[static_cast<size_t>(&section - sections.data())];
            }
            std::vector<BoundedTerrainRun> boundedRuns;
            std::vector<uint16_t> cutoutTextures;
            std::vector<uint16_t> solidTextures;
            std::vector<uint16_t> atlasTiles;
            std::array<std::vector<uint16_t>, 2> cutoutQuadTextures;
            bool cutoutTextureFormatsKnown = true;
            uint64_t version = 0, surfaceRevision = 0;
            float minY = 0, maxY = 0;
            int cx = 0, cz = 0;
            int size = 16;
            int visMin = 0;
            CaveColumn conn;
            size_t cullIndex = SIZE_MAX, blendIndex = SIZE_MAX;
            uint32_t secVis = ~0u;
            // Only these bits of secVis can hide a section of this mesh. Keep
            // secVis itself intact for non-mesh queries such as SectionReached.
            uint32_t meshSectionBits = ~0u;
            uint32_t SectionBit(int sectionY) const {
                const int64_t bit = int64_t{sectionY} - visMin;
                return bit >= 0 && bit < 32 ? 1u << bit : 0u;
            }
            // Set once on upload. A complete layer can be issued as one range when
            // no section or face is excluded. Keep sparse and reordered meshes exact.
            std::array<bool, kRenderLayerCount> contiguous{};
            void PrepareLayerRanges() {
                contiguous.fill(true);
                meshSectionBits = 0;
                std::array<uint64_t, kRenderLayerCount> next{};
                for (const auto& section : sections) {
                    meshSectionBits |= SectionBit(section.sy);
                    for (size_t layer = 0; layer < kRenderLayerCount; ++layer) {
                        if (!section.count[layer])
                            continue;
                        contiguous[layer] = contiguous[layer] && section.start[layer] == next[layer];
                        next[layer] += section.count[layer];
                    }
                }
                for (size_t layer = 0; layer < kRenderLayerCount; ++layer)
                    contiguous[layer] = contiguous[layer] && next[layer] == layerCount[layer];
            }
            // Leaves the sections at these heights out of every draw list.
            void HideSections(std::span<const int> heights);
            // The index ranges of a layer without hidden sections: emit(first, count).
            template <class Emit> void EachLayerRange(size_t layer, Emit&& emit) const {
                if (!layerCount[layer])
                    return;
                if (allSections.empty()) {
                    emit(iOff[layer], layerCount[layer]);
                    return;
                }
                for (const Section& section : sections)
                    if (section.count[layer])
                        emit(iOff[layer] + section.start[layer], section.count[layer]);
            }
        };
        struct Visible {
            const Chunk* chunk;
            float distance;
            uint8_t planeMask;
            bool whole = false;
            SectionSelection selected{};
        };
        struct Run {
            uint32_t page, first, count;
            bool operator==(const Run&) const = default;
        };
        struct GatheredTerrain {
            conduit::buffer_handle indices;
            std::span<const GatheredTerrainBatch> batches;
        };
        struct GatheredBlend {
            conduit::buffer_handle vertices;
            std::span<const BlendBatch> batches;
            bool uploading = false;
        };
        GatheredBlend GatherBlendedTerrain(RenderLayer layer, std::span<const Run> runs, uint64_t byteBudget);
        void RecordBlendCopies(conduit::command_list& list);
        struct CullRecord {
            float minX, minY, minZ, maxX, maxY, maxZ;
            uint32_t first, count;
            int32_t chunkX, chunkZ;
            uint32_t flags, pad;
        };
        struct CullBucket {
            uint32_t page, first, count;
        };
        void BuildCullRecords(RenderLayer layer, std::vector<CullRecord>& records,
                              std::vector<CullBucket>& buckets, bool caveCulling = true, bool append = false,
                              std::span<const CullColumn<Chunk>> ordered = {}) const;
        uint64_t CaveEpoch() const {
            return caveEpoch;
        }
        uint64_t MeshEpoch() const {
            return meshEpoch;
        }
        uint64_t VisibleSurfaceEpoch() const {
            return visibleSurfaceEpoch;
        }
        bool UnderMemoryPressure() const {
            return memoryPressure;
        }
        uint64_t ShadowContentEpoch() const {
            return meshEpoch + translucentRevision;
        }
        bool CutoutUsesTexture(uint16_t tile) const;
        bool OpaqueUsesTexture(uint16_t tile) const;
        bool KnowsCutoutTextures() const;
        // Whether any mesh shows this tile, in any layer.
        bool DrawsAtlasTile(uint16_t tile) const;

        void Init(Gpu& gpu) {
            this->gpu = &gpu;
        }
        void Shutdown();
        void Clear();

        struct Backup {
            std::vector<std::vector<uint8_t>> blobs;
        };
        Backup Save();

        void ReleaseGpu();

        bool Load(Backup&& backup);

        bool Update(bool lod, int cx, int cz, int size, const Tessellator& tess, uint64_t version);
        void Remove(bool lod, int cx, int cz);
        void ReleaseEmptyPages();
        void RequestTrim();
        void PrefetchTerrain();
        void RecordTrimCopies(conduit::command_list& list);

        // Select does this itself. Call it first only for cull records built before the selection.
        void UpdateCave(float camX, float camY, float camZ, double now);
        void Select(const Frustum& frustum, float camX, float camY, float camZ, int cullRadius,
                    bool caveCulling, double now, bool translucentOnly = false,
                    const StaticDepthGrid* depthGrid = nullptr);
        uint64_t ProbeSceneEpoch(const Frustum& frustum, float camX, float camY, float camZ, int cullRadius,
                                 bool caveCulling, double now);
        // faceCamera: leave out the faces of solid and culled-cutout sections that point away from that
        // position (what the GPU culling does for the plain renderer); null keeps every face.
        void CollectRuns(RenderLayer layer, bool farToNear, std::vector<Run>& out,
                         const float* faceCamera = nullptr);
        // The returned view is consumed immediately, before the next selection or mesh mutation.
        std::span<const Run> CollectRunsView(RenderLayer layer, bool farToNear, std::vector<Run>& scratch,
                                             const float* faceCamera = nullptr);
        // Nonzero only for the exact cached view returned by CollectRunsView.
        uint64_t RunRevision(RenderLayer layer, std::span<const Run> runs) const;
        // Consumed with the same direct opaque run list, before any cache mutation.
        GatheredTerrain GatherDirectTerrain(RenderLayer layer, std::span<const Run> runs,
                                            uint32_t indexBudget);
        bool SectionReached(int sx, int sy, int sz, bool caveCulling) const;
        // Sections that plugins leave out of the picture. Replaces the previous list; a column that is
        // meshed again keeps them hidden. Only columns whose list changed are published again.
        void SetHiddenSections(std::span<const glm::ivec3> cells);
        struct SectionView {
            Frustum frustum{};
            float camX = 0, camZ = 0;
            int cullRadius = 0;
            bool caveCulling = false;
        };
        // Every meshed section in this many columns around the centre, all of them for a negative radius:
        // visit(cell, drawn, hidden).
        void VisitSections(const SectionView& view, int cx, int cz, int radius,
                           const std::function<void(const glm::ivec3&, bool, bool)>& visit) const;

        // The returned view borrows either the worker result or the supplied
        // conversion scratch. Upload consumes it before either can be reused.
        using ExtendFn = std::function<std::span<const uint8_t>(const Tessellator&, std::vector<uint8_t>&)>;
        void SetExtension(uint32_t bytesPerVertex, ExtendFn convert);
        uint32_t ExtensionBytes() const {
            return extBytes;
        }
        void SetVertexStride(uint32_t bytes);
        uint32_t VertexStride() const {
            return vertexStride;
        }
        uint32_t VertexStride(uint32_t page) const {
            return pages[page].vb.ElementBytes();
        }
        uint32_t VertexCapacity(uint32_t page) const {
            return pages[page].vb.Capacity();
        }
        void SetHalfUvPacking(bool enabled, bool positions = false);
        uint64_t FormatEpoch() const {
            return formatEpoch;
        }
        conduit::buffer_handle Extension(uint32_t page) const {
            return pages[page].ext.Buffer();
        }

        conduit::buffer_handle Vertices(uint32_t page) const {
            return pages[page].vb.Buffer();
        }
        conduit::buffer_handle Indices(uint32_t page, RenderLayer layer) const {
            (void)page;
            (void)layer;
            return pattern.Buffer();
        }
        uint32_t PatternIndices() const {
            return patternQuads * 6;
        }
        // The shared pattern starts at zero and is independent of the terrain vertex layout.
        conduit::buffer_handle QuadIndicesFor(uint32_t quads) const {
            return quads <= patternQuads ? pattern.Buffer() : conduit::buffer_handle{};
        }
        bool EnsureLocalPattern();
        conduit::buffer_handle LocalIndices() const {
            return localPattern.Buffer();
        }
        void ResortTranslucent(float x, float y, float z);
        size_t Pages() const {
            return pages.size();
        }
        // Changes with every chunk that enters or leaves the page and is never used twice.
        uint64_t PageRevision(uint32_t page) const {
            return pages[page].revision;
        }
        size_t Chunks() const {
            return chunks.size();
        }
        size_t LodTiles() const {
            return lods.size();
        }
        const std::unordered_map<int64_t, Chunk>& ChunkMap() const {
            return chunks;
        }
        const std::unordered_map<int64_t, Chunk>& LodMap() const {
            return lods;
        }

        struct Change {
            int64_t key;
            bool lod;
        };
        void TrackChanges(bool on) {
            tracking = on;
            changes.clear();
            clearedAll = false;
        }
        void TakeChanges(std::vector<Change>& out, bool& cleared) {
            out.swap(changes);
            changes.clear();
            cleared = clearedAll;
            clearedAll = false;
        }
        static int64_t KeyOf(int cx, int cz) {
            return Key(cx, cz);
        }
        static int KeyX(int64_t key) {
            return static_cast<int>(key >> 32);
        }
        static int KeyZ(int64_t key) {
            return static_cast<int>(static_cast<uint32_t>(key));
        }
        bool Empty() const {
            return chunks.empty() && lods.empty();
        }
        // Changes with the meshes and with the sections that plugins hide.
        uint64_t Generation() const {
            return generation + hiddenRevision;
        }
        uint64_t VertexBytes() const;
        uint64_t PackedVertexBytes() const;
        uint64_t IndexBytes() const;

    private:
        friend struct ChunkMeshStoreTestAccess;
        struct RunCache {
            bool valid = false, farToNear = false, faceCull = false;
            std::array<float, 3> camera{};
            std::vector<Run> runs;
            uint64_t revision = 0;
        };
        struct SelectionCache {
            bool valid = false, caveCulling = false, reused = false;
            const StaticDepthGrid* depthGrid = nullptr;
            uint64_t meshEpoch = 0, caveEpoch = 0, translucentEpoch = 0;
            Frustum frustum{};
            std::array<float, 3> camera{};
            int radius = 0;
            std::vector<Visible> visible, sortScratch;
            std::vector<uint64_t> sectionMasks;
            DistantTerrainOrder distantOrder;
            std::array<RunCache, kRenderLayerCount> runs;
        };
        void SelectTerrain(const Frustum& frustum, float camX, float camY, float camZ, int cullRadius,
                           bool caveCulling, double now, bool translucentOnly,
                           const StaticDepthGrid* depthGrid, size_t cacheSlot);
        void SelectColumns(SelectionCache& selection, bool translucentOnly);
        void ClearSelections();
        struct SurfaceStamp {
            uint64_t content;
            uint32_t sections, page, vertexOffset;
            bool operator==(const SurfaceStamp&) const = default;
        };
        void StampVisibleSurfaces(std::span<const Visible> visible, bool caveCulling);
        std::vector<SurfaceStamp> visibleSurfaces, nextVisibleSurfaces;
        uint64_t visibleSurfaceEpoch = 0;
        struct GatheredLayer {
            std::vector<Run> runs;
            std::vector<GatheredTerrainBatch> batches;
            conduit::buffer_handle indices{};
            uint64_t meshEpoch = 0, runRevision = 0;
            unsigned stableFrames = 0, retireFrames = 0;
            bool attempted = false;
        };
        std::array<GatheredLayer, kRenderLayerCount> gatheredLayers;
        struct BlendCopy {
            conduit::buffer_handle source;
            uint64_t from, to, bytes;
        };
        struct BlendCache {
            static constexpr uint64_t kCopyBytesPerFrame = 1u << 20;
            std::vector<Run> runs;
            std::vector<BlendCopy> copies;
            std::vector<BlendBatch> batches;
            conduit::buffer_handle buffer{};
            uint64_t meshEpoch = 0, sortEpoch = 0, runRevision = 0;
            uint32_t stableFrames = 0, retireFrames = 0;
            size_t uploaded = 0;
            bool attempted = false;
        };
        std::array<BlendCache, 2> blendCaches;
        void InvalidateGatheredTerrain();
        void DestroyGatheredTerrain();
        void BuildRuns(SelectionCache& selection, RenderLayer layer, bool farToNear, std::vector<Run>& out,
                       const float* faceCamera) const;
        struct Page {
            Arena vb;
            Arena ext;
            int emptyFrames = 0;
            uint64_t revision = 0;
            bool live = false, retiring = false;
        };
        static int64_t Key(int cx, int cz) {
            return (static_cast<int64_t>(cx) << 32) | static_cast<uint32_t>(cz);
        }
        std::future<Arena> nextVertices, nextIndices;
        void DiscardPrefetch(bool wait);
        int CreatePage(uint32_t minVerts, uint32_t stride);
        bool EnsurePattern(uint32_t quads);
        std::array<QuadUploadRanges, 2> SortQuads(SortCache& sc, float x, float y, float z) const;
        static bool BuildPage(conduit::device& dev, uint32_t vCap, uint32_t extBytes, uint32_t vertexStride,
                              Page& out);
        static void DestroyPage(conduit::device& dev, Page& p);
        bool Alloc(uint32_t v, Chunk& out, uint32_t stride);
        void Free(Chunk& c);
        using MeshMap = std::unordered_map<int64_t, Chunk>;
        // Replacements share removal's cleanup, but publish only one change.
        void EraseMesh(MeshMap& target, MeshMap::iterator it, bool lod) {
            if (lod)
                LodDrop(it->second);
            Free(it->second);
            UnindexChunk(it->second);
            target.erase(it);
        }
        void ClearMeshData();
        bool Upload(MeshMap& target, bool lod, int cx, int cz, int size, const Tessellator& tess,
                    uint64_t version);

        struct LodGroup {
            float x0 = 0, z0 = 0, x1 = 0, z1 = 0, minY = 0, maxY = 0;
            std::vector<const Chunk*> members;
        };
        void LodAdd(const Chunk& chunk);
        void LodDrop(const Chunk& chunk);
        static void Recalc(LodGroup& group);
        std::unordered_map<int64_t, LodGroup> lodGroups;

        void Note(int64_t key, bool lod) {
            if (tracking)
                changes.push_back({key, lod});
        }
        void NoteAll() {
            if (tracking) {
                changes.clear();
                clearedAll = true;
            }
        }
        bool tracking = false, clearedAll = false;
        std::vector<Change> changes;

        uint32_t extBytes = 0;
        uint32_t vertexStride = sizeof(Vertex);
        bool halfUvPacking = false, halfPositionPacking = false;
        uint64_t formatEpoch = 0;
        void DropPages();
        ExtendFn extConvert;
        Gpu* gpu = nullptr;
        std::vector<Page> pages;
        uint64_t pageRevision = 0;
        unsigned trimFrames = 0;
        unsigned residencyTick = 0, memoryProbeTick = 0;
        bool memoryPressure = false;
        unsigned trimCopyDelay = 0;
        Arena pattern, localPattern;
        float sortX = 0, sortY = 0, sortZ = 0;
        bool sortKnown = false, sortSettled = false;
        uint64_t sortEpoch = 0;
        TranslucentNeighborhood sortNeighborhood;
        uint32_t patternQuads = 0;
        std::vector<std::pair<Arena, int>> retiredPatterns;
        MeshMap chunks;
        // Sorted heights of the hidden sections of each column.
        std::unordered_map<int64_t, std::vector<int>> hiddenSections;
        uint64_t hiddenRevision = 0;
        // Scan compact bounds before dereferencing mesh data. Bounds stay
        // constant for the lifetime of an upload.
        struct Candidate {
            Chunk* chunk;
            int cx, cz;
            float minY, maxY;
        };
        std::vector<Candidate> candidates, blended;
        // Around every column since the last clear.
        float lowestY = 0, highestY = 0;
        RegionMasks regions;
        void IndexChunk(Chunk& chunk);
        void UnindexChunk(Chunk& chunk);
        MeshMap lods;
        static constexpr size_t kAllSections = 0, kBlendedSections = 1, kProbeSourceColumns = 2;
        // The probe tracks which allocations could contribute opaque geometry.
        // Its coarse selection is separate from the sorted draw ranges.
        std::array<SelectionCache, 3> selections;
        size_t selected = 0;
        uint64_t selectionBuilds = 0, columnBuilds = 0, runBuilds = 0;
        uint64_t generation = 1;
        uint64_t caveGeneration = 0;
        uint64_t caveEpoch = 0;
        uint64_t meshEpoch = 0, translucentRevision = 0;
        mutable uint64_t cutoutTextureEpoch = ~0ull;
        mutable std::array<uint64_t, 1024> cutoutTextureBits{};
        mutable std::array<uint64_t, 1024> opaqueTextureBits{};
        mutable bool cutoutTexturesKnown = false;
        mutable uint64_t atlasTileEpoch = ~0ull;
        mutable std::array<uint64_t, 1024> atlasTileBits{};
        double caveLastRun = 0.0;
        int caveCam[3] = {0, 0, 0};
        // The columns in one list and by position, kept until a column comes or goes.
        struct CaveMap {
            uint64_t generation = 0;
            int minX = 0, minZ = 0, width = 0, depth = 0, minSection = 0, maxSection = 0;
            std::vector<Chunk*> columns;
            std::vector<const Chunk*> grid;
        } caveMap;
        void MapCaveColumns();
        CaveTraversal caveTraversal;
    };
}
