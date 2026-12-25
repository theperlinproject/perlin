#pragma once
#include "client/systems/renderer/gpu/terrain/FixedCullPlan.hpp"
#include <array>
#include <memory>
#include <future>
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/terrain/CaveTraversal.hpp"
#include "client/systems/renderer/gpu/terrain/TranslucentSort.hpp"
#include "client/systems/renderer/gpu/terrain/DistantTerrainOrder.hpp"

#include <functional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::gpu {

    class ChunkMeshStore {
    public:
        struct Section {
            float minY, maxY;
            int sy = 0;
            std::array<uint32_t, kRenderLayerCount> start{};
            std::array<uint32_t, kRenderLayerCount> count{};
            bool split = false;
            std::array<std::array<uint32_t, kFaceGroups>, kSplitLayers> faces{};
            uint8_t validFaceSplits = 0xffu;
        };
        struct SortCache {
            struct Range {
                uint32_t quad, quads;
            };
            uint32_t stride = sizeof(Vertex);
            std::vector<uint8_t> vertices;
            std::vector<uint8_t> ext;
            std::vector<float> centers;
            // Source vertices and centres stay in their original order.
            std::vector<uint32_t> order;
            std::vector<Range> ranges;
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
            uint64_t version = 0;
            float minY = 0, maxY = 0;
            int cx = 0, cz = 0;
            int size = 16;
            int visMin = 0;
            CaveColumn conn;
            size_t cullIndex = SIZE_MAX, blendIndex = SIZE_MAX;
            uint32_t secVis = ~0u;
            // Set once on upload. A complete layer can be issued as one range when
            // no section or face is excluded. Keep sparse and reordered meshes exact.
            std::array<bool, kRenderLayerCount> contiguous{};
            void PrepareLayerRanges() {
                contiguous.fill(true);
                std::array<uint64_t, kRenderLayerCount> next{};
                for (const auto& section : sections)
                    for (size_t layer = 0; layer < kRenderLayerCount; ++layer) {
                        if (!section.count[layer])
                            continue;
                        contiguous[layer] = contiguous[layer] && section.start[layer] == next[layer];
                        next[layer] += section.count[layer];
                    }
                for (size_t layer = 0; layer < kRenderLayerCount; ++layer)
                    contiguous[layer] = contiguous[layer] && next[layer] == layerCount[layer];
            }
        };
        struct Visible {
            const Chunk* chunk;
            float distance;
            uint8_t planeMask;
            bool whole = false;
            uint32_t secBegin = 0, secEnd = 0;
        };
        struct Run {
            uint32_t page, first, count;
        };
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
        uint64_t ShadowContentEpoch() const {
            return meshEpoch + translucentRevision;
        }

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

        void Update(bool lod, int cx, int cz, int size, const Tessellator& tess, uint64_t version);
        void UpdateDistantTile(int x, int z, int widthChunks, const Tessellator& tess, uint64_t version);
        void Remove(bool lod, int cx, int cz);
        void ReleaseEmptyPages();
        void RequestTrim();
        void PrefetchTerrain();
        void RecordTrimCopies(conduit::command_list& list);

        void Select(const Frustum& frustum, float camX, float camY, float camZ, int cullRadius,
                    bool caveCulling, double now, bool translucentOnly = false);
        // faceCamera: leave out the faces of solid and culled-cutout sections that point away from that
        // position (what the GPU culling does for the plain renderer); null keeps every face.
        void CollectRuns(RenderLayer layer, bool farToNear, std::vector<Run>& out,
                         const float* faceCamera = nullptr);
        // The returned view is consumed immediately, before the next selection or mesh mutation.
        std::span<const Run> CollectRunsView(RenderLayer layer, bool farToNear, std::vector<Run>& scratch,
                                             const float* faceCamera = nullptr);
        bool SectionReached(int sx, int sy, int sz, bool caveCulling) const;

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
        uint64_t Generation() const {
            return generation;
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
        };
        struct SelectionCache {
            bool valid = false, caveCulling = false, reused = false;
            uint64_t meshEpoch = 0, caveEpoch = 0;
            Frustum frustum{};
            std::array<float, 3> camera{};
            int radius = 0;
            std::vector<Visible> visible;
            std::vector<const Section*> sections;
            DistantTerrainOrder distantOrder;
            std::array<RunCache, kRenderLayerCount> runs;
        };
        void ClearSelections();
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
        void Upload(MeshMap& target, int64_t key, bool lod, int cx, int cz, int size, const Tessellator& tess,
                    uint64_t version);
        void UpdateCave(float camX, float camY, float camZ, double now);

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
        // Scan compact bounds before dereferencing mesh data. Bounds stay
        // constant for the lifetime of an upload.
        struct Candidate {
            Chunk* chunk;
            int cx, cz;
            float minY, maxY;
        };
        std::vector<Candidate> candidates, blended;
        void IndexChunk(Chunk& chunk);
        void UnindexChunk(Chunk& chunk);
        MeshMap lods;
        // The renderer alternates all-terrain and translucent-only queries when GPU culling or its
        // CPU fallback/statistics is used. Retain only those two CPU descriptions, never frame handles.
        std::array<SelectionCache, 2> selections;
        size_t selected = 0;
        uint64_t selectionBuilds = 0, runBuilds = 0;
        uint64_t generation = 1;
        uint64_t caveGeneration = 0;
        uint64_t caveEpoch = 0;
        uint64_t meshEpoch = 0, translucentRevision = 0;
        double caveLastRun = 0.0;
        int caveCam[3] = {0, 0, 0};
        std::vector<const Chunk*> caveGrid;
        CaveTraversal caveTraversal;
    };
}
