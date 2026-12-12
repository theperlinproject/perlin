#include "client/systems/renderer/gpu/terrain/Buffers.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/gpu/GpuTerrain.hpp"
#include "client/systems/renderer/gpu/ActiveTerrainBuckets.hpp"
#include "client/systems/renderer/gpu/ChunkChangeSet.hpp"
#include "client/systems/renderer/gpu/RecordCompaction.hpp"
#include "client/systems/renderer/gpu/TerrainWorkPolicy.hpp"
#include "client/systems/renderer/gpu/TerrainRecordSummary.hpp"
#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/NearStreamPlan.hpp"
#include "client/systems/renderer/gpu/DepthPyramidPlan.hpp"

#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <utility>

namespace perlin::gpu {
    extern const unsigned char kTerrainGraphDxil[];
    extern const size_t kTerrainGraphDxilSize;

    using namespace terrain;
    namespace {
        constexpr uint32_t kOtherGroup = 3;
        conduit::shader_handle MakeCompute(Gpu& g, const char* name) {
            const conduit::shader_library& library = g.Library();
            const conduit::program_info* info = library.find(name);
            if (!info)
                return {};
            const conduit::shader_target target = g.ShaderTarget();
            const auto code = library.code(*info, conduit::shader_stage::compute, target);
            if (code.empty())
                return {};
            conduit::shader_desc sd;
            sd.stage = conduit::shader_stage::compute;
            sd.format = conduit::shader_library::format_for(target);
            sd.code = code;
            sd.entry = conduit::shader_library::entry_for(conduit::shader_stage::compute, target);
            sd.name = name;
            return g.Dev().create_shader(sd);
        }

        uint32_t MaxRuns(const GpuTerrain::Record& r) {
            return TerrainRecordCommandBound(r.flags, r.faces);
        }
    }
    namespace terrain {
        conduit::buffer_handle MakeBuffer(Gpu& g, uint64_t bytes, conduit::buffer_usage usage,
                                          uint32_t stride, const char* name) {
            conduit::buffer_desc b;
            b.size = std::max<uint64_t>(bytes, 16);
            b.usage = usage;
            b.memory = conduit::memory_class::gpu_only;
            b.stride = stride;
            b.cross_queue = g.Settings().asyncTerrainCompute;
            b.name = name;
            return g.Dev().create_buffer(b);
        }

        void Drop(Gpu& g, conduit::buffer_handle& b) {
            if (!b)
                return;
            g.ForgetBuffer(b);
            g.Dev().destroy(b);
            b = {};
        }
    }

    int GpuTerrain::LayerSlot(RenderLayer layer) {
        for (size_t i = 0; i < kLayers.size(); i++)
            if (kLayers[i] == layer)
                return static_cast<int>(i);
        return -1;
    }

    uint32_t GpuTerrain::VisibleFaces(const Record& r, const float c[3], float m) {
        uint32_t mask = 1u << kOtherGroup;
        if (c[0] > r.minX - m)
            mask |= 1u << 0;
        if (c[1] > r.minY - m)
            mask |= 1u << 1;
        if (c[2] > r.minZ - m)
            mask |= 1u << 2;
        if (c[2] < r.maxZ + m)
            mask |= 1u << 4;
        if (c[1] < r.maxY + m)
            mask |= 1u << 5;
        if (c[0] < r.maxX + m)
            mask |= 1u << 6;
        return mask;
    }

    uint32_t GpuTerrain::Runs(const Record& r, uint32_t mask, uint32_t first[4], uint32_t count[4]) {
        uint32_t runs = 0, offset = r.first;
        bool open = false;
        for (uint32_t g = 0; g < kFaceGroups; g++) {
            const uint32_t n = r.faces[g];
            if (n && (mask & (1u << g))) {
                if (open) {
                    count[runs - 1] += n;
                } else if (runs < 4) {
                    first[runs] = offset;
                    count[runs] = n;
                    runs++;
                    open = true;
                }
            } else if (n) {
                open = false;
            }
            offset += n;
        }
        return runs;
    }

    bool GpuTerrain::CreatePipelines() {
        conduit::device& dev = gpu->Dev();
        cullShader = MakeCompute(*gpu, "terrain_cull");
        hizShader = MakeCompute(*gpu, "hiz_build");
        if (!cullShader || !hizShader)
            return false;
        const auto cs = conduit::shader_stage::compute;
        const conduit::bind_layout_entry cullEntries[] = {
            {0, conduit::binding_type::storage_buffer, cs},
            {1, conduit::binding_type::storage_buffer, cs},
            {2, conduit::binding_type::storage_buffer, cs},
            {3, conduit::binding_type::storage_buffer_rw, cs},
            {4, conduit::binding_type::storage_buffer_rw, cs},
            {5, conduit::binding_type::storage_buffer_rw, cs},
            {6, conduit::binding_type::storage_buffer_rw, cs},
            {7, conduit::binding_type::storage_buffer_rw, cs},
            {8, conduit::binding_type::uniform_buffer, cs},
            {9, conduit::binding_type::storage_buffer, cs},
            {10, conduit::binding_type::storage_buffer_rw, cs},
        };
        conduit::bind_layout_desc bl;
        bl.entries = cullEntries;
        bl.name = "terrain cull bindings";
        cullLayout = dev.create_bind_layout(bl);
        const conduit::bind_layout_entry hizEntries[] = {
            {0, conduit::binding_type::sampled_texture, cs},
            {1, conduit::binding_type::storage_buffer_rw, cs},
        };
        bl.entries = hizEntries;
        bl.name = "depth pyramid bindings";
        hizLayout = dev.create_bind_layout(bl);

        conduit::pipeline_layout_desc pl;
        pl.sets[0] = cullLayout;
        pl.push_constant_bytes = sizeof(CullPush);
        pl.push_constant_stages = cs;
        pl.name = "terrain cull layout";
        cullPipelineLayout = dev.create_pipeline_layout(pl);
        pl.sets[0] = hizLayout;
        pl.push_constant_bytes = sizeof(HizPush);
        pl.name = "depth pyramid layout";
        hizPipelineLayout = dev.create_pipeline_layout(pl);

        conduit::compute_pipeline_desc cp;
        cp.compute = cullShader;
        cp.layout = cullPipelineLayout;
        cp.name = "terrain_cull";
        cullPipeline = dev.create_compute_pipeline(cp);
        cp.compute = hizShader;
        cp.layout = hizPipelineLayout;
        cp.name = "hiz_build";
        hizPipeline = dev.create_compute_pipeline(cp);
        return cullLayout && hizLayout && cullPipelineLayout && hizPipelineLayout && cullPipeline &&
               hizPipeline;
    }

    bool GpuTerrain::Init(Gpu& g, ChunkMeshStore& store) {
        Shutdown();
        gpu = &g;
        meshes = &store;
        const conduit::device_features& f = g.Caps().features;
        if (!f.multi_draw_indirect || !f.draw_indirect_count || !f.compute_dispatch || !f.indexed_indirect ||
            g.Caps().limits.max_push_constant_bytes < std::max(sizeof(CullPush), sizeof(HizPush)))
            return false;
        if (!CreatePipelines())
            return false;
        conduit::device& dev = g.Dev();
        const uint32_t frames = std::max(1u, g.Frames());
        for (uint32_t i = 0; i < frames; i++) {
            conduit::buffer_desc bd;
            bd.size = 512;
            bd.usage = conduit::buffer_usage::uniform;
            bd.memory = conduit::memory_class::upload;
            bd.cross_queue = g.Settings().asyncTerrainCompute;
            bd.name = "terrain cull params";
            const conduit::buffer_handle b = dev.create_buffer(bd);
            uint8_t* map = b ? dev.map(b) : nullptr;
            if (!map)
                return false;
            paramBuffers.push_back(b);
            paramMaps.push_back(map);
        }
        groups.assign(frames, {});
        if (!EnsureRecordCapacity(16384) || !EnsureBuckets(64) || !EnsureCaveCapacity(4096))
            return false;
        chunkTable = MakeBuffer(g, 4096 * sizeof(ChunkRow),
                                conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst,
                                sizeof(ChunkRow), "terrain chunk table");
        if (!chunkTable)
            return false;
        chunkTableCapacity = 4096;
        TryWorkGraph();
        store.TrackChanges(true);
        resync = true;
        ready = true;
        return true;
    }

    void GpuTerrain::Shutdown() {
        if (meshes)
            meshes->TrackChanges(false);
        if (gpu) {
            conduit::device& dev = gpu->Dev();
            ReleaseHizGroup();
            for (conduit::bind_group_handle h : groups)
                dev.destroy(h);
            dev.destroy(graphPipeline);
            for (conduit::buffer_handle b :
                 {recordBuffer, visibility, bucketBuffer, caveBuffer, commandsEarly, commandsLate, counts,
                  hiz, chunkTable, commandsShadow})
                if (b) {
                    gpu->ForgetBuffer(b);
                    dev.destroy(b);
                }
            for (conduit::buffer_handle b : paramBuffers)
                dev.destroy(b);
            dev.destroy(cullPipeline);
            dev.destroy(hizPipeline);
            dev.destroy(cullPipelineLayout);
            dev.destroy(hizPipelineLayout);
            dev.destroy(cullLayout);
            dev.destroy(hizLayout);
            dev.destroy(cullShader);
            dev.destroy(hizShader);
        }
        *this = GpuTerrain{};
    }

    bool GpuTerrain::EnsureRecordCapacity(uint32_t wanted, bool trim) {
        if (wanted <= recordCapacity && (!trim || recordCapacity <= 4 * uint64_t(std::max(wanted, 16384u))))
            return true;
        uint32_t size = trim ? 16384u : std::max(recordCapacity, 16384u);
        while (size < wanted)
            size *= 2;
        const auto storage = conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst;
        auto nextRecords =
            MakeBuffer(*gpu, uint64_t{size} * sizeof(Record), storage, sizeof(Record), "terrain records");
        auto nextVisibility = MakeBuffer(*gpu, uint64_t{size} * 4, storage, 4, "terrain visibility");
        if (!nextRecords || !nextVisibility) {
            Drop(*gpu, nextRecords);
            Drop(*gpu, nextVisibility);
            return wanted <= recordCapacity;
        }
        const uint64_t bytes = uint64_t{size} * sizeof(uint32_t);
        void* zero = gpu->StageBuffer(nextVisibility, conduit::state::shader_write, 0, bytes);
        if (!zero) {
            Drop(*gpu, nextRecords);
            Drop(*gpu, nextVisibility);
            return wanted <= recordCapacity;
        }
        std::memset(zero, 0, static_cast<size_t>(bytes));
        Drop(*gpu, recordBuffer);
        Drop(*gpu, visibility);
        recordBuffer = nextRecords;
        visibility = nextVisibility;
        recordCapacity = size;
        mirror.resize(size, Record{});
        if (trim)
            mirror.shrink_to_fit();
        dirtyRanges.clear();
        if (highWater)
            dirtyRanges.push_back({0, highWater});
        groupsDirty = true;
        cacheValid = false;
        return true;
    }

    bool GpuTerrain::EnsureBuckets(uint32_t wanted) {
        if (wanted > bucketCapacity) {
            uint32_t size = std::max(bucketCapacity, 64u);
            while (size < wanted)
                size *= 2;
            Drop(*gpu, bucketBuffer);
            Drop(*gpu, counts);
            bucketUploaded.clear();
            bucketBuffer = MakeBuffer(*gpu, uint64_t{size} * 8,
                                      conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst, 8,
                                      "terrain buckets");
            counts = MakeBuffer(*gpu, uint64_t{size} * 4 * 4,
                                conduit::buffer_usage::storage | conduit::buffer_usage::indirect |
                                    conduit::buffer_usage::copy_dst,
                                4, "terrain draw counts");
            if (!bucketBuffer || !counts)
                return false;
            bucketCapacity = size;
            layoutDirty = groupsDirty = true;
        }
        if (bucketNeed.size() < wanted) {
            bucketNeed.resize(wanted, 0);
            bucketBase.resize(wanted, 0);
            bucketCap.resize(wanted, 0);
            layoutDirty = true;
        }
        return true;
    }

    bool GpuTerrain::EnsureCaveCapacity(uint32_t wanted, bool trim) {
        if (wanted <= caveCapacity && (!trim || caveCapacity <= 4 * uint64_t(std::max(wanted, 4096u))))
            return true;
        uint32_t size = trim ? 4096u : std::max(caveCapacity, 4096u);
        while (size < wanted)
            size *= 2;
        auto next =
            MakeBuffer(*gpu, uint64_t{size} * 4,
                       conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst, 4, "terrain caves");
        if (!next)
            return wanted <= caveCapacity;
        Drop(*gpu, caveBuffer);
        caveBuffer = next;
        caveCapacity = size;
        caveBits.resize(size, ~0u);
        caveUploaded.clear();
        if (trim) {
            caveBits.shrink_to_fit();
            caveUploaded.shrink_to_fit();
        }
        caveBuilt = ~0ull;
        groupsDirty = true;
        cacheValid = false;
        return true;
    }

    bool GpuTerrain::EnsureHiz(uint32_t w, uint32_t h) {
        if (w == hizW && h == hizH && hiz)
            return true;
        DepthPyramidPlan plan;
        if (!DepthPyramidPlan::Build(w, h, gpu->Caps().limits.max_buffer_size, plan))
            return false;
        const uint32_t total = plan.floats;
        if (!hiz || total > hizFloats) {
            ReleaseHizGroup();
            Drop(*gpu, hiz);
            hiz = MakeBuffer(*gpu, uint64_t{total} * 4, conduit::buffer_usage::storage, 4, "depth pyramid");
            if (!hiz)
                return false;
            hizFloats = total;
            groupsDirty = true;
        }
        hizW = w;
        hizH = h;
        hizLevels = plan.levels;
        hizOffsets = plan.offsets;
        return true;
    }

    void GpuTerrain::ReleaseHizGroup() {
        if (hizGroup)
            gpu->Dev().destroy(hizGroup);
        hizGroup = {};
        hizGroupDepth = {};
    }

    conduit::bind_group_handle GpuTerrain::HizGroup(conduit::texture_handle depth) {
        const uint64_t epoch = gpu->TextureLifetimeEpoch();
        if (hizGroup && hizGroupDepth == depth && hizGroupTextureEpoch == epoch)
            return hizGroup;
        ReleaseHizGroup();
        conduit::bind_group_entry entries[2]{};
        entries[0].binding = 0;
        entries[0].texture.texture = depth;
        entries[1].binding = 1;
        entries[1].buffer = {hiz, 0, 0};
        conduit::bind_group_desc bg;
        bg.layout = hizLayout;
        bg.entries = entries;
        bg.name = "depth pyramid group";
        hizGroup = gpu->Dev().create_bind_group(bg);
        if (hizGroup) {
            hizGroupDepth = depth;
            hizGroupTextureEpoch = epoch;
            ++stats.hizGroupBuilds;
            return hizGroup;
        }
        // Preserve the original transient allocation path under descriptor pressure.
        bg.per_frame = true;
        const auto transient = gpu->Dev().create_bind_group(bg);
        if (transient)
            ++stats.hizGroupBuilds;
        return transient;
    }

    void GpuTerrain::RebuildGroups() {
        conduit::device& dev = gpu->Dev();
        if (!hiz && !EnsureHiz(2, 2)) {
            for (auto& group : groups) {
                dev.destroy(group);
                group = {};
            }
            return;
        }
        for (size_t i = 0; i < groups.size(); i++) {
            dev.destroy(groups[i]);
            const conduit::bind_group_entry entries[] = {
                {0, 0, {recordBuffer, 0, 0}, {}, {}},
                {1, 0, {bucketBuffer, 0, 0}, {}, {}},
                {2, 0, {caveBuffer, 0, 0}, {}, {}},
                {3, 0, {visibility, 0, 0}, {}, {}},
                {4, 0, {commandsEarly, 0, 0}, {}, {}},
                {5, 0, {commandsLate, 0, 0}, {}, {}},
                {6, 0, {counts, 0, 0}, {}, {}},
                {7, 0, {hiz, 0, 0}, {}, {}},
                {8, 0, {paramBuffers[i], 0, sizeof(Params)}, {}, {}},
                {9, 0, {chunkTable, 0, 0}, {}, {}},
                {10, 0, {commandsShadow, 0, 0}, {}, {}},
            };
            conduit::bind_group_desc bg;
            bg.layout = cullLayout;
            bg.entries = entries;
            bg.name = "terrain cull group";
            groups[i] = dev.create_bind_group(bg);
        }
        groupsDirty = false;
    }

    uint32_t GpuTerrain::AllocBlock(uint32_t size) {
        if (const auto it = freeBlocks.find(size); it != freeBlocks.end() && !it->second.empty()) {
            const uint32_t start = it->second.back();
            it->second.pop_back();
            return start;
        }
        const uint32_t start = highWater;
        highWater += size;
        return start;
    }

    void GpuTerrain::FreeBlock(uint32_t start, uint32_t size) {
        for (uint32_t i = start; i < start + size; i++) {
            const Record& r = mirror[i];
            if (r.bucket != ~0u && r.bucket < bucketNeed.size()) {
                const uint32_t need = (bucketNeed[r.bucket] -= MaxRuns(r));
                if (!need || bucketCap[r.bucket] > 4 * std::max<uint64_t>(need, 256))
                    layoutDirty = true;
            }
            mirror[i] = Record{};
            mirror[i].bucket = ~0u;
        }
        liveRecords -= size;
        dirtyRanges.push_back({start, size});
        freeBlocks[size].push_back(start);
    }

    void GpuTerrain::BuildRecords(const ChunkMeshStore::Chunk& g, bool lod, uint32_t caveSlot,
                                  std::vector<Record>& out) const {
        out.clear();
        if (g.page < 0)
            return;
        const float s = static_cast<float>(g.size);
        const float x0 = static_cast<float>(g.cx) * s, z0 = static_cast<float>(g.cz) * s;
        for (size_t li = 0; li < kLayers.size(); li++) {
            const RenderLayer layer = kLayers[li];
            const size_t slot = static_cast<size_t>(layer);
            if (!g.layerCount[slot])
                continue;
            const int split = SplitSlot(layer);
            for (const ChunkMeshStore::Section& sec : g.sections) {
                if (!sec.count[slot])
                    continue;
                Record r{};
                r.minX = x0;
                r.minY = sec.minY;
                r.minZ = z0;
                r.maxX = x0 + s;
                r.maxY = sec.maxY;
                r.maxZ = z0 + s;
                r.first = g.iOff[slot] + sec.start[slot];
                r.bucket = static_cast<uint32_t>(g.page) * static_cast<uint32_t>(kLayers.size()) +
                           static_cast<uint32_t>(li);
                bool faced = false;
                if (split >= 0 && sec.split) {
                    uint32_t sum = 0;
                    for (uint32_t n : sec.faces[static_cast<size_t>(split)])
                        sum += n;
                    if (sum == sec.count[slot]) {
                        for (int k = 0; k < kFaceGroups; k++)
                            r.faces[k] = sec.faces[static_cast<size_t>(split)][static_cast<size_t>(k)];
                        faced = true;
                    }
                }
                if (!faced)
                    r.faces[kOtherGroup] = sec.count[slot];
                r.flags = TerrainRecordFlags(lod, r.faces);
                r.chunkX = g.cx;
                r.chunkZ = g.cz;
                r.caveSlot = caveSlot;
                r.caveBit = 255u;
                if (!lod && !g.conn.empty()) {
                    const int bit = sec.sy - g.visMin;
                    if (bit >= 0 && bit < 32)
                        r.caveBit = static_cast<uint32_t>(bit);
                }
                out.push_back(r);
            }
        }
    }

    void GpuTerrain::Release(const Key& key) {
        const auto it = entries.find(key);
        if (it == entries.end())
            return;
        if (it->second.size)
            FreeBlock(it->second.start, it->second.size);
        if (it->second.caveSlot != ~0u) {
            caveBits[it->second.caveSlot] = ~0u;
            caveFree.push_back(it->second.caveSlot);
        }
        entries.erase(it);
        chunkTableDirty = true;
    }

    void GpuTerrain::Place(const Key& key, const ChunkMeshStore::Chunk& g) {
        static thread_local std::vector<Record> built;
        uint32_t caveSlot = ~0u;
        if (!key.lod) {
            if (!caveFree.empty()) {
                caveSlot = caveFree.back();
                caveFree.pop_back();
            } else {
                caveSlot = caveHigh++;
            }
            if (!EnsureCaveCapacity(caveHigh)) {
                ready = false;
                return;
            }
            caveBuilt = ~0ull;
        }
        BuildRecords(g, key.lod, caveSlot, built);
        Entry e;
        e.caveSlot = caveSlot;
        e.size = static_cast<uint32_t>(built.size());
        if (e.size) {
            e.start = AllocBlock(e.size);
            if (!EnsureRecordCapacity(highWater)) {
                ready = false;
                return;
            }
            const uint32_t buckets = static_cast<uint32_t>(meshes->Pages() * kLayers.size());
            if (!EnsureBuckets(buckets)) {
                ready = false;
                return;
            }
            for (uint32_t i = 0; i < e.size; i++) {
                mirror[e.start + i] = built[i];
                const uint32_t b = built[i].bucket;
                if (b >= bucketNeed.size() && !EnsureBuckets(b + 1)) {
                    ready = false;
                    return;
                }
                if (!bucketNeed[b])
                    layoutDirty = true;
                bucketNeed[b] += MaxRuns(built[i]);
                if (bucketNeed[b] > bucketCap[b])
                    layoutDirty = true;
            }
            dirtyRanges.push_back({e.start, e.size});
            liveRecords += e.size;
            stats.uploadedRecords += e.size;
        }
        stats.rebuiltChunks++;
        entries[key] = e;
        chunkTableDirty = true;
    }

    void GpuTerrain::FullResync() {
        for (auto& [key, e] : entries)
            if (e.size)
                for (uint32_t i = e.start; i < e.start + e.size; i++)
                    mirror[i] = Record{}, mirror[i].bucket = ~0u;
        entries.clear();
        freeBlocks.clear();
        caveFree.clear();
        caveHigh = 0;
        std::ranges::fill(caveBits, ~0u);
        std::ranges::fill(bucketNeed, 0u);
        if (highWater)
            dirtyRanges.push_back({0, highWater});
        highWater = liveRecords = 0;
        for (const auto& [key, g] : meshes->ChunkMap()) {
            Place({key, false}, g);
            if (!ready)
                return;
        }
        for (const auto& [key, g] : meshes->LodMap()) {
            Place({key, true}, g);
            if (!ready)
                return;
        }
        caveBuilt = ~0ull;
        layoutDirty = true;
        const uint64_t bytes = uint64_t{recordCapacity} * sizeof(uint32_t);
        if (bytes) {
            void* zero = gpu->StageBuffer(visibility, conduit::state::shader_write, 0, bytes);
            if (!zero) {
                ready = false;
                return;
            }
            std::memset(zero, 0, static_cast<size_t>(bytes));
        }
    }

    void GpuTerrain::CompactRecords() {
        std::vector<Entry*> ordered;
        ordered.reserve(entries.size());
        for (auto& [key, entry] : entries)
            ordered.push_back(&entry);
        highWater = CompactRecordRanges(std::span(ordered), mirror);
        freeBlocks.clear();
        caveFree.clear();
        caveHigh = 0;
        // Renumber cave masks consistently with their records; UploadCave
        // reconstructs each mask from the same live chunk on this frame.
        for (Entry* entry : ordered) {
            if (entry->caveSlot == ~0u)
                continue;
            entry->caveSlot = caveHigh++;
            for (uint32_t i = entry->start; i < entry->start + entry->size; ++i)
                mirror[i].caveSlot = entry->caveSlot;
        }
        dirtyRanges.clear();
        if (highWater)
            dirtyRanges.push_back({0, highWater});
        caveUploaded.clear();
        caveBuilt = ~0ull;
        chunkTableDirty = layoutDirty = true;
        cacheValid = false;
        occlusionProbe.Reset();
        // As with FullResync, discard temporal visibility history whenever
        // records move; stale history belongs to different sections now.
        if (highWater) {
            const uint64_t bytes = uint64_t(highWater) * sizeof(uint32_t);
            void* zero = gpu->StageBuffer(visibility, conduit::state::shader_write, 0, bytes);
            if (!zero) {
                ready = false;
                return;
            }
            std::memset(zero, 0, static_cast<size_t>(bytes));
        }
    }

    void GpuTerrain::SyncChunks() {
        bool cleared = false;
        meshes->TakeChanges(changes, cleared);
        if (cleared || resync) {
            resync = false;
            changes.clear();
            FullResync();
            return;
        }
        if (changes.empty())
            return;
        static thread_local ChunkChangeSet seen;
        seen.Reset(changes.size());
        static thread_local std::vector<std::pair<uint32_t, uint32_t>> fresh;
        fresh.clear();
        for (const ChunkMeshStore::Change& c : changes) {
            const Key key{c.key, c.lod};
            if (!seen.Insert(key.key, key.lod))
                continue;
            Release(key);
            const auto& map = c.lod ? meshes->LodMap() : meshes->ChunkMap();
            const auto it = map.find(c.key);
            if (it == map.end() || it->second.page < 0)
                continue;
            Place(key, it->second);
            const auto placed = entries.find(key);
            if (!ready) {
                changes.clear();
                return;
            }
            if (placed != entries.end() && placed->second.size)
                fresh.emplace_back(placed->second.start, placed->second.start + placed->second.size);
        }
        changes.clear();
        if (!fresh.empty()) {
            std::ranges::sort(fresh);
            size_t i = 0;
            while (i < fresh.size()) {
                uint32_t from = fresh[i].first, to = fresh[i++].second;
                while (i < fresh.size() && fresh[i].first <= to)
                    to = std::max(to, fresh[i++].second);
                // One staged range per contiguous group rather than a
                // succession of 1 KiB copies and upload descriptors.
                const uint64_t bytes = uint64_t{to - from} * sizeof(uint32_t);
                void* zero =
                    gpu->StageBuffer(visibility, conduit::state::shader_write, uint64_t{from} * 4, bytes);
                if (!zero) {
                    ready = false;
                    return;
                }
                std::memset(zero, 0, static_cast<size_t>(bytes));
            }
        }
    }

    void GpuTerrain::Layout() {
        const uint32_t buckets = static_cast<uint32_t>(meshes->Pages() * kLayers.size());
        if (!EnsureBuckets(std::max<uint32_t>(1u, buckets))) {
            ready = false;
            return;
        }
        if (bucketNeed.size() > buckets) {
            bucketNeed.resize(buckets);
            bucketBase.resize(buckets);
            bucketCap.resize(buckets);
        }
        bucketCount = static_cast<uint32_t>(bucketNeed.size());
        // Early indirect commands have two bounded regions. Keep shader word
        // addressing within uint32 and honor the largest native buffer size.
        const uint64_t capacityLimit =
            std::min<uint64_t>(UINT32_MAX / 10u, gpu->Caps().limits.max_buffer_size / (2u * kCommandBytes));
        uint64_t total = 0;
        for (uint32_t b = 0; b < bucketCount; b++) {
            const uint64_t need = bucketNeed[b];
            if (!need || need > bucketCap[b] || bucketCap[b] > 4 * std::max<uint64_t>(need, 256)) {
                const uint64_t desired = need ? std::bit_ceil(need + need / 4 + 64) : 0;
                if (desired > capacityLimit) {
                    ready = false;
                    return;
                }
                bucketCap[b] = static_cast<uint32_t>(desired);
            }
            if (bucketCap[b] > capacityLimit - total) {
                ready = false;
                return;
            }
            bucketBase[b] = static_cast<uint32_t>(total);
            total += bucketCap[b];
        }
        if (total > commandCapacity || commandCapacity > 4 * std::max<uint64_t>(total, 4096)) {
            const uint64_t size = std::min(capacityLimit, std::bit_ceil(std::max<uint64_t>(total, 4096)));
            const auto usage = conduit::buffer_usage::storage | conduit::buffer_usage::indirect;
            auto early =
                MakeBuffer(*gpu, uint64_t{size} * 2u * kCommandBytes, usage, 4, "terrain draws early/near");
            auto late = MakeBuffer(*gpu, uint64_t{size} * kCommandBytes, usage, 4, "terrain draws late");
            auto shadow =
                MakeBuffer(*gpu, uint64_t{size} * kCommandBytes, usage, 4, "terrain shadow casters");
            if (early && late && shadow) {
                Drop(*gpu, commandsEarly);
                Drop(*gpu, commandsLate);
                Drop(*gpu, commandsShadow);
                commandsEarly = early;
                commandsLate = late;
                commandsShadow = shadow;
                commandCapacity = static_cast<uint32_t>(size);
                groupsDirty = true;
            } else {
                Drop(*gpu, early);
                Drop(*gpu, late);
                Drop(*gpu, shadow);
                if (total > commandCapacity) {
                    ready = false;
                    return;
                }
            }
        }
        bucketTable.resize(bucketCount);
        for (uint32_t b = 0; b < bucketCount; b++)
            bucketTable[b] = {bucketBase[b], bucketCap[b]};
        bool staged = true;
        submission::DirtySpans(
            std::span<const std::array<uint32_t, 2>>(bucketTable),
            std::span<const std::array<uint32_t, 2>>(bucketUploaded), 8, [&](size_t first, size_t count) {
                if (!staged)
                    return;
                const size_t bytes = count * sizeof(bucketTable[0]);
                void* dest = gpu->StageBuffer(bucketBuffer, conduit::state::shader_read_other,
                                              first * sizeof(bucketTable[0]), bytes);
                if (!dest) {
                    staged = false;
                    return;
                }
                std::memcpy(dest, bucketTable.data() + first, bytes);
            });
        if (!staged) {
            ready = false;
            bucketUploaded.clear();
            return;
        }
        bucketUploaded.assign(bucketTable.begin(), bucketTable.end());
        BuildActiveTerrainBuckets(bucketNeed, bucketCap, activeBuckets);
        layoutDirty = false;
    }

    void GpuTerrain::UploadRange(uint32_t first, uint32_t count) {
        if (!count)
            return;
        gpu->WriteBuffer(recordBuffer, conduit::state::shader_read_other, uint64_t{first} * sizeof(Record),
                         mirror.data() + first, uint64_t{count} * sizeof(Record));
    }

    void GpuTerrain::UploadCave() {
        if (caveHigh == 0)
            return;
        for (const auto& [key, e] : entries) {
            if (key.lod || e.caveSlot == ~0u)
                continue;
            const auto it = meshes->ChunkMap().find(key.key);
            caveBits[e.caveSlot] = it == meshes->ChunkMap().end() ? ~0u : it->second.secVis;
        }
        const std::span<const uint32_t> current(caveBits.data(), caveHigh);
        submission::DirtySpans(
            current, std::span<const uint32_t>(caveUploaded), 16, [&](size_t first, size_t count) {
                gpu->WriteBuffer(caveBuffer, conduit::state::shader_read_other, uint64_t{first} * 4,
                                 current.data() + first, uint64_t{count} * 4);
            });
        caveUploaded.assign(current.begin(), current.end());
    }

}
