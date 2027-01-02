#include "client/systems/renderer/gpu/device/IndirectPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainFaceSplit.hpp"
#include "client/systems/renderer/gpu/terrain/Buffers.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/gpu/terrain/GpuTerrain.hpp"
#include "client/systems/renderer/gpu/terrain/ActiveTerrainBuckets.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkChangeSet.hpp"
#include "client/systems/renderer/gpu/terrain/RecordCompaction.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainWorkPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainRecordSummary.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/device/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/terrain/NearStreamPlan.hpp"
#include "client/systems/renderer/gpu/terrain/DepthPyramidPlan.hpp"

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
    }
    namespace terrain {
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
        if (!cullShader || !CreateHizPipeline())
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
            {11, conduit::binding_type::storage_buffer, cs},
        };
        conduit::bind_layout_desc bl;
        bl.entries = cullEntries;
        bl.name = "terrain cull bindings";
        cullLayout = dev.create_bind_layout(bl);
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = cullLayout;
        pl.push_constant_bytes = sizeof(CullPush);
        pl.push_constant_stages = cs;
        pl.name = "terrain cull layout";
        cullPipelineLayout = dev.create_pipeline_layout(pl);
        conduit::compute_pipeline_desc cp;
        cp.compute = cullShader;
        cp.layout = cullPipelineLayout;
        cp.name = "terrain_cull";
        cullPipeline = dev.create_compute_pipeline(cp);
        return cullLayout && cullPipelineLayout && cullPipeline;
    }

    bool GpuTerrain::CreateHizPipeline() {
        if (gpu->UseDepthGather() && gpu->Sampler(SamplerKind::PointClamp)) {
            if (TryHizPipeline(true))
                return true;
            ReleaseHizPipeline();
        }
        return TryHizPipeline(false);
    }

    void GpuTerrain::ReleaseHizPipeline() {
        auto& dev = gpu->Dev();
        dev.destroy(std::exchange(hizPipeline, {}));
        dev.destroy(std::exchange(hizPipelineLayout, {}));
        dev.destroy(std::exchange(hizLayout, {}));
        dev.destroy(std::exchange(hizShader, {}));
        hizGather = false;
    }

    bool GpuTerrain::TryHizPipeline(bool gather) {
        conduit::device& dev = gpu->Dev();
        const char* name = gather ? "hiz_build_depth_gather" : "hiz_build";
        hizShader = MakeCompute(*gpu, name);
        if (!hizShader)
            return false;
        const auto compute = conduit::shader_stage::compute;
        const conduit::bind_layout_entry entries[] = {
            {0, conduit::binding_type::sampled_texture, compute},
            {1, conduit::binding_type::storage_buffer_rw, compute},
            {2, conduit::binding_type::sampler, compute},
        };
        conduit::bind_layout_desc bindings;
        bindings.entries = std::span(entries, gather ? 3u : 2u);
        bindings.name = "depth pyramid bindings";
        hizLayout = dev.create_bind_layout(bindings);
        if (!hizLayout)
            return false;
        conduit::pipeline_layout_desc layout;
        layout.sets[0] = hizLayout;
        layout.push_constant_bytes = sizeof(HizPush);
        layout.push_constant_stages = compute;
        layout.name = "depth pyramid layout";
        hizPipelineLayout = dev.create_pipeline_layout(layout);
        if (!hizPipelineLayout)
            return false;
        conduit::compute_pipeline_desc pipeline;
        pipeline.compute = hizShader;
        pipeline.layout = hizPipelineLayout;
        pipeline.name = name;
        hizPipeline = dev.create_compute_pipeline(pipeline);
        if (!hizPipeline ||
            (gather && dev.get_pipeline_status(hizPipeline) != conduit::pipeline_status::ready))
            return false;
        hizGather = gather;
        return true;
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
        slotConstants.resize(frames);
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

    bool GpuTerrain::CreateDepthCellsPipeline() {
        if (probePipelineAttempted)
            return static_cast<bool>(probePipeline);
        probePipelineAttempted = true;
        if (!gpu->Caps().features.compute_dispatch ||
            !conduit::has(gpu->Caps().format_support(conduit::format::d32_float),
                          conduit::format_use::sampled))
            return false;
        auto& dev = gpu->Dev();
        probeShader = MakeCompute(*gpu, "terrain_depth_cells");
        if (!probeShader)
            return false;
        const auto compute = conduit::shader_stage::compute;
        const conduit::bind_layout_entry storage{0, conduit::binding_type::storage_buffer_rw, compute};
        const conduit::bind_layout_entry texture{0, conduit::binding_type::sampled_texture, compute};
        conduit::bind_layout_desc bindings;
        bindings.entries = std::span(&storage, 1);
        bindings.name = "terrain depth cells output";
        probeLayout = dev.create_bind_layout(bindings);
        bindings.entries = std::span(&texture, 1);
        bindings.name = "terrain depth cells source";
        probeTextureLayout = dev.create_bind_layout(bindings);
        if (!probeLayout || !probeTextureLayout)
            return false;
        conduit::pipeline_layout_desc layout;
        layout.sets[0] = probeLayout;
        layout.sets[1] = probeTextureLayout;
        probePipelineLayout = dev.create_pipeline_layout(layout);
        if (!probePipelineLayout)
            return false;
        conduit::compute_pipeline_desc pipeline;
        pipeline.compute = probeShader;
        pipeline.layout = probePipelineLayout;
        pipeline.name = "terrain depth cells";
        probePipeline = dev.create_compute_pipeline(pipeline);
        return static_cast<bool>(probePipeline);
    }

    bool GpuTerrain::CreateVisibilityMaskPipeline() {
        if (probeMaskAttempted)
            return static_cast<bool>(probeMaskPipeline);
        probeMaskAttempted = true;
        if (!gpu->Caps().features.compute_dispatch ||
            !conduit::has(gpu->Caps().format_support(conduit::format::r32_uint),
                          conduit::format_use::sampled))
            return false;
        auto& dev = gpu->Dev();
        probeMaskShader = MakeCompute(*gpu, "terrain_visibility_mask");
        if (!probeMaskShader)
            return false;
        const auto compute = conduit::shader_stage::compute;
        const conduit::bind_layout_entry entries[] = {
            {0, conduit::binding_type::storage_buffer_rw, compute},
            {1, conduit::binding_type::uniform_buffer, compute},
        };
        const conduit::bind_layout_entry texture{0, conduit::binding_type::sampled_texture, compute};
        conduit::bind_layout_desc bindings;
        bindings.entries = entries;
        bindings.name = "terrain visibility mask output";
        probeMaskLayout = dev.create_bind_layout(bindings);
        bindings.entries = std::span(&texture, 1);
        bindings.name = "terrain visibility mask source";
        probeMaskTextureLayout = dev.create_bind_layout(bindings);
        if (!probeMaskLayout || !probeMaskTextureLayout)
            return false;
        conduit::pipeline_layout_desc layout;
        layout.sets[0] = probeMaskLayout;
        layout.sets[1] = probeMaskTextureLayout;
        probeMaskPipelineLayout = dev.create_pipeline_layout(layout);
        if (!probeMaskPipelineLayout)
            return false;
        conduit::compute_pipeline_desc pipeline;
        pipeline.compute = probeMaskShader;
        pipeline.layout = probeMaskPipelineLayout;
        pipeline.name = "terrain visibility mask";
        probeMaskPipeline = dev.create_compute_pipeline(pipeline);
        return static_cast<bool>(probeMaskPipeline);
    }

    void GpuTerrain::Shutdown() {
        if (meshes)
            meshes->TrackChanges(false);
        if (gpu) {
            conduit::device& dev = gpu->Dev();
            faces.Shutdown();
            ReleaseHizGroup();
            for (conduit::bind_group_handle h : groups)
                dev.destroy(h);
            dev.destroy(graphPipeline);
            for (conduit::buffer_handle b :
                 {recordBuffer, visibility, bucketBuffer, caveBuffer, commandsEarly, commandsLate, counts, lateDispatch,
                  hiz, chunkTable, commandsShadow, orderBuffer, probeReadback, probeCells, probeIdReadback,
                  probeMaskBuffer, probeMaskReadback})
                if (b) {
                    gpu->ForgetBuffer(b);
                    dev.destroy(b);
                }
            for (conduit::buffer_handle b : paramBuffers)
                dev.destroy(b);
            dev.destroy(cullPipeline);
            ReleaseHizPipeline();
            dev.destroy(cullPipelineLayout);
            dev.destroy(cullLayout);
            dev.destroy(cullShader);
            dev.destroy(probePipeline);
            dev.destroy(probePipelineLayout);
            dev.destroy(probeLayout);
            dev.destroy(probeTextureLayout);
            dev.destroy(probeShader);
            dev.destroy(probeMaskPipeline);
            dev.destroy(probeMaskPipelineLayout);
            dev.destroy(probeMaskLayout);
            dev.destroy(probeMaskTextureLayout);
            dev.destroy(probeMaskShader);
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
            MakeBuffer(*gpu, uint64_t{size} * sizeof(TerrainWire), storage, sizeof(TerrainWire), "terrain records");
        // Keep the candidate list beyond capacity, never beyond highWater:
        // increasing the live range must not expose candidate IDs as history.
        const bool nativeIndirect = gpu->Api() == conduit::api::vulkan || gpu->Api() == conduit::api::d3d12;
        const auto& adapter = gpu->Caps().adapter;
        const bool worklist = nativeIndirect && !PERLIN_ENV("PERLIN_NO_INDIRECT_CULL") &&
            (PERLIN_ENV("PERLIN_FORCE_INDIRECT_CULL") ||
             (adapter.type == conduit::adapter_type::discrete && adapter.dedicated_vram >= (4ull << 30)));
        auto nextVisibility = MakeBuffer(*gpu, uint64_t{size} * (worklist ? 8 : 4), storage, 4,
                                         "terrain visibility");
        const bool allocatedList = worklist && nextVisibility;
        if (!nextVisibility && worklist)
            nextVisibility = MakeBuffer(*gpu, uint64_t{size} * 4, storage, 4, "terrain visibility");
        auto nextOrder = MakeBuffer(*gpu, uint64_t{size} * 4, storage, 4, "terrain record order");
        if (!nextRecords || !nextVisibility || !nextOrder) {
            Drop(*gpu, nextRecords);
            Drop(*gpu, nextVisibility);
            Drop(*gpu, nextOrder);
            return wanted <= recordCapacity;
        }
        const uint64_t bytes = uint64_t{size} * sizeof(uint32_t);
        if (!gpu->StageZero(nextVisibility, conduit::state::shader_write, 0, bytes)) {
            Drop(*gpu, nextRecords);
            Drop(*gpu, nextVisibility);
            Drop(*gpu, nextOrder);
            return wanted <= recordCapacity;
        }
        Drop(*gpu, recordBuffer);
        Drop(*gpu, visibility);
        Drop(*gpu, orderBuffer);
        recordBuffer = nextRecords;
        visibility = nextVisibility;
        hasWorklist = allocatedList;
        if (hasWorklist && !lateDispatch)
            lateDispatch = MakeBuffer(*gpu, sizeof(conduit::dispatch_indirect_command),
                                      conduit::buffer_usage::indirect | conduit::buffer_usage::copy_dst,
                                      4, "terrain late dispatch");
        orderBuffer = nextOrder;
        recordOrder.Clear();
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
            counts = MakeBuffer(*gpu, uint64_t{size} * 16 + 16,
                                conduit::buffer_usage::storage | conduit::buffer_usage::indirect |
                                    conduit::buffer_usage::copy_dst | conduit::buffer_usage::copy_src,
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
        caveColumns.resize(size);
        caveUploaded.clear();
        if (trim) {
            caveBits.shrink_to_fit();
            caveColumns.shrink_to_fit();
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
        static const bool allowPairs = !PERLIN_ENV("PERLIN_NO_HIZ_PAIRS");
        const bool paired = hizGather && allowPairs && w >= 8 && h >= 8 && plan.PackCorners();
        const bool fuse = paired && IndirectPolicy(gpu->Caps().adapter).fuse_depth;
        if (gpu->Api() == conduit::api::d3d12 || fuse)
            plan.LimitToTwoBatches();
        if (fuse)
            plan.LimitToTwoBatches(true);
        const uint32_t total = plan.floats;
        if (!hiz || total > hizFloats) {
            ReleaseHizGroup();
            Drop(*gpu, hiz);
            hiz = MakeBuffer(*gpu, uint64_t{total} * 4,
                             conduit::buffer_usage::storage | conduit::buffer_usage::copy_src, 4,
                             "depth pyramid");
            if (!hiz)
                return false;
            hizFloats = total;
            groupsDirty = true;
        }
        hizPaired = paired;
        hizFused = fuse && plan.levels == 9;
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
        conduit::bind_group_entry entries[3]{};
        entries[0].binding = 0;
        entries[0].texture.texture = depth;
        entries[1].binding = 1;
        entries[1].buffer = {hiz, 0, 0};
        if (hizGather) {
            entries[2].binding = 2;
            entries[2].sampler = gpu->Sampler(SamplerKind::PointClamp);
        }
        conduit::bind_group_desc bg;
        bg.layout = hizLayout;
        bg.entries = std::span(entries, hizGather ? 3u : 2u);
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
                {11, 0, {orderBuffer, 0, 0}, {}, {}},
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

    void GpuTerrain::FreeBlock(const RecordBlock& block, bool replacing) {
        for (const RecordRun& run : block.runs) {
            if (!run.count || run.bucket >= bucketNeed.size())
                continue;
            const uint32_t need = (bucketNeed[run.bucket] -= run.commands);
            if (!need || bucketCap[run.bucket] > 4 * std::max<uint64_t>(need, 256))
                layoutDirty = true;
        }
        if (!replacing) {
            for (uint32_t i = block.start; i < block.start + block.size; i++) {
                mirror[i] = Record{};
                mirror[i].bucket = ~0u;
            }
            dirtyRanges.push_back({block.start, block.size});
        }
        liveRecords -= block.size;
        freeBlocks[block.size].push_back(block.start);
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
                r.side = s;
                r.minX = x0;
                r.minY = sec.minY;
                r.minZ = z0;
                r.maxX = x0 + s;
                r.maxY = sec.maxY;
                r.maxZ = z0 + s;
                r.first = g.iOff[slot] + sec.start[slot];
                r.bucket = static_cast<uint32_t>(g.page) * static_cast<uint32_t>(kLayers.size()) +
                           static_cast<uint32_t>(li);
                if (HasCompleteFaceSplit(sec, layer)) {
                    for (int k = 0; k < kFaceGroups; k++)
                        r.faces[k] = sec.faces[static_cast<size_t>(split)][static_cast<size_t>(k)];
                } else {
                    r.faces[kOtherGroup] = sec.count[slot];
                }
                r.flags = TerrainRecordFlags(lod, r.faces);
                r.chunkX = g.cx;
                r.chunkZ = g.cz;
                r.caveSlot = caveSlot;
                r.caveBit = 255u;
                if (!lod && g.conn.count != 0) {
                    const int bit = sec.sy - g.visMin;
                    if (bit >= 0 && bit < 32)
                        r.caveBit = static_cast<uint32_t>(bit);
                }
                out.push_back(r);
            }
        }
    }

    void GpuTerrain::Release(const Key& key, bool replacing) {
        const auto it = entries.find(key);
        if (it == entries.end())
            return;
        if (it->second.size)
            FreeBlock(it->second, replacing);
        if (it->second.caveSlot != ~0u) {
            caveBits[it->second.caveSlot] = ~0u;
            caveColumns[it->second.caveSlot] = nullptr;
            caveFree.push_back(it->second.caveSlot);
        }
        nearGrid.Remove(it->second);
        entries.erase(it);
        chunkTableDirty = true;
    }

    void GpuTerrain::Place(const Key& key, const ChunkMeshStore::Chunk& g, bool replace) {
        static thread_local std::vector<Record> built;
        bool builtAlready = false;
        uint32_t replacedStart = ~0u;
        uint32_t previousSlot = ~0u;
        if (replace) {
            if (const auto it = entries.find(key); it != entries.end()) {
                Entry& entry = it->second;
                previousSlot = entry.caveSlot;
                BuildRecords(g, key.lod, previousSlot, built);
                builtAlready = true;
                // Relighting and material edits can change vertex data without
                // changing a single cull input. Retain the GPU span and bucket
                // layout, but refresh live pointers and the independent cave mask.
                if (entry.size == built.size() && (built.empty() ||
                        std::memcmp(mirror.data() + entry.start, built.data(), built.size() * sizeof(Record)) == 0)) {
                    entry.chunk = &g;
                    if (previousSlot != ~0u) {
                        caveColumns[previousSlot] = &g;
                        if (caveBits[previousSlot] != g.secVis) {
                            caveBits[previousSlot] = g.secVis;
                            cavePending = true;
                        }
                    }
                    // SyncChunks still clears history for the replaced mesh.
                    return;
                }
                // Same-size allocations are reused immediately from the LIFO free list.
                // Keep the old bytes for exact per-section comparisons below.
                if (entry.size == built.size())
                    replacedStart = entry.start;
                Release(key, replacedStart != ~0u);
            }
        }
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
            caveBits[caveSlot] = g.secVis;
            caveColumns[caveSlot] = &g;
            cavePending = true;
        }
        if (!builtAlready || caveSlot != previousSlot)
            BuildRecords(g, key.lod, caveSlot, built);
        Entry e;
        e.caveSlot = caveSlot;
        e.chunk = &g;
        e.size = static_cast<uint32_t>(built.size());
        if (e.size) {
            static_cast<RecordBlock&>(e) =
                SummarizeRecords(std::span<const Record>(built), AllocBlock(e.size));
            if (!EnsureRecordCapacity(highWater)) {
                ready = false;
                return;
            }
            const uint32_t buckets = static_cast<uint32_t>(meshes->Pages() * kLayers.size());
            if (!EnsureBuckets(buckets)) {
                ready = false;
                return;
            }
            if (e.start == replacedStart) {
                uint32_t begin = 0;
                for (uint32_t i = 0; i < e.size; ++i) {
                    if (std::memcmp(&mirror[e.start + i], &built[i], sizeof(Record)))
                        continue;
                    if (i > begin) {
                        dirtyRanges.emplace_back(e.start + begin, i - begin);
                        stats.uploadedRecords += i - begin;
                    }
                    begin = i + 1;
                }
                if (begin < e.size) {
                    dirtyRanges.emplace_back(e.start + begin, e.size - begin);
                    stats.uploadedRecords += e.size - begin;
                }
            } else {
                dirtyRanges.emplace_back(e.start, e.size);
                stats.uploadedRecords += e.size;
            }
            std::ranges::copy(built, mirror.begin() + e.start);
            for (const RecordRun& run : e.runs) {
                if (!run.count)
                    continue;
                const uint32_t b = run.bucket;
                if (b >= bucketNeed.size() && !EnsureBuckets(b + 1)) {
                    ready = false;
                    return;
                }
                if (!bucketNeed[b])
                    layoutDirty = true;
                bucketNeed[b] += run.commands;
                if (bucketNeed[b] > bucketCap[b])
                    layoutDirty = true;
            }
            liveRecords += e.size;
        }
        stats.rebuiltChunks++;
        auto& stored = entries[key];
        stored = e;
        nearGrid.Add(stored);
        chunkTableDirty = true;
    }

    void GpuTerrain::FullResync() {
        shadowPlan.Invalidate();
        // With an empty free list all new records overwrite a dense prefix.
        // Nothing beyond highWater participates in the next dispatch.
        nearPlan.Invalidate();
        tilesValid = false;
        previousChunks.clear();
        dirtyRanges.clear();
        nearGrid.Clear();
        entries.clear();
        freeBlocks.clear();
        caveFree.clear();
        caveHigh = 0;
        std::ranges::fill(caveBits, ~0u);
        std::ranges::fill(bucketNeed, 0u);
        highWater = liveRecords = 0;
        entries.reserve(meshes->ChunkMap().size() + meshes->LodMap().size());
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
        dirtyRanges.clear();
        if (highWater)
            dirtyRanges.emplace_back(0, highWater);
        layoutDirty = true;
        const uint64_t bytes = uint64_t{highWater} * sizeof(uint32_t);
        if (bytes) {
            if (!gpu->StageZero(visibility, conduit::state::shader_write, 0, bytes)) {
                ready = false;
                return;
            }
        }
    }

    void GpuTerrain::CompactRecords() {
        shadowPlan.Invalidate();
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
            caveColumns[entry->caveSlot] = entry->chunk;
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
        usingSecondaryProbe = false;
        // As with FullResync, discard temporal visibility history whenever
        // records move; stale history belongs to different sections now.
        if (highWater) {
            const uint64_t bytes = uint64_t(highWater) * sizeof(uint32_t);
            if (!gpu->StageZero(visibility, conduit::state::shader_write, 0, bytes)) {
                ready = false;
                return;
            }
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
            const auto& map = c.lod ? meshes->LodMap() : meshes->ChunkMap();
            const auto it = map.find(c.key);
            if (it == map.end() || it->second.page < 0) {
                Release(key);
                continue;
            }
            Place(key, it->second, true);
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
            if (!std::ranges::is_sorted(fresh))
                std::ranges::sort(fresh);
            size_t i = 0;
            while (i < fresh.size()) {
                uint32_t from = fresh[i].first, to = fresh[i++].second;
                while (i < fresh.size() && fresh[i].first <= to)
                    to = std::max(to, fresh[i++].second);
                // One staged range per contiguous group rather than a
                // succession of 1 KiB copies and upload descriptors.
                const uint64_t bytes = uint64_t{to - from} * sizeof(uint32_t);
                if (!gpu->StageZero(visibility, conduit::state::shader_write, uint64_t{from} * 4, bytes)) {
                    ready = false;
                    return;
                }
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
            std::span<const std::array<uint32_t, 2>>(bucketUploaded), 0, [&](size_t first, size_t count) {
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
        auto* dest = static_cast<std::byte*>(gpu->StageBuffer(
            recordBuffer, conduit::state::shader_read_other, uint64_t{first} * sizeof(TerrainWire),
            uint64_t{count} * sizeof(TerrainWire)));
        if (!dest) {
            ready = false;
            return;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const auto record = TerrainWire::Pack(mirror[first + i]);
            std::memcpy(dest + i * sizeof(record), &record, sizeof(record));
        }
    }

    void GpuTerrain::UploadCave() {
        if (caveBuilt != meshes->CaveEpoch()) {
            for (uint32_t slot = 0; slot < caveHigh; ++slot)
                if (const auto* column = caveColumns[slot])
                    caveBits[slot] = column->secVis;
            caveBuilt = meshes->CaveEpoch();
        }
        cavePending = false;
        if (caveHigh == 0)
            return;
        const std::span<const uint32_t> current(caveBits.data(), caveHigh);
        if (current.size() == caveUploaded.size() &&
            std::memcmp(current.data(), caveUploaded.data(), current.size_bytes()) == 0)
            return;
        submission::DirtySpans(
            current, std::span<const uint32_t>(caveUploaded), 0, [&](size_t first, size_t count) {
                gpu->WriteBuffer(caveBuffer, conduit::state::shader_read_other, uint64_t{first} * 4,
                                 current.data() + first, uint64_t{count} * 4);
            });
        caveUploaded.assign(current.begin(), current.end());
    }

}
