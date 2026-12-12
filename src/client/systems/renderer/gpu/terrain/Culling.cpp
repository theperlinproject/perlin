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
        constexpr uint32_t kFlagLod = 1u;
        constexpr uint32_t kOptFaces = 1u, kOptCave = 2u, kOptHiz = 4u, kOptReuseCoarse = 32u;
        constexpr float kFaceMargin = 0.5f;
    }
    void GpuTerrain::TryWorkGraph() {
        static const bool wanted = PERLIN_ENV("PERLIN_WORK_GRAPHS") != nullptr;
        if (!wanted)
            return;
        const auto say = [](const char* what) {
            std::fprintf(stderr, "[workgraph] %s\n", what);
        };
        if (gpu->Api() != conduit::api::d3d12)
            return say("off: work graphs need the Direct3D 12 renderer");
        if (!gpu->Caps().features.work_graphs)
            return say("off: this gpu or driver has no work graphs tier 1.0 (shader model 6.8)");
        if (!kTerrainGraphDxilSize)
            return say("off: this build has no work graph shader (dxc was not available for d3d12)");
        conduit::work_graph_desc wd;
        wd.library = std::span<const uint8_t>(kTerrainGraphDxil, kTerrainGraphDxilSize);
        wd.program = "terrain_cull_graph";
        wd.layout = cullPipelineLayout;
        wd.name = "terrain cull graph";
        graphPipeline = gpu->Dev().create_work_graph(wd);
        say(graphPipeline ? "on: the early terrain cull runs as a work graph (chunks -> sections)"
                          : "off: creating the work graph failed, see the conduit error above");
    }

    void GpuTerrain::UploadChunkTable() {
        std::vector<ChunkRow> rows;
        rows.reserve(entries.size());
        for (const auto& [key, e] : entries) {
            if (!e.size)
                continue;
            ChunkRow row{};
            row.start = e.start;
            row.count = e.size;
            const Record& first = mirror[e.start];
            row.chunkX = first.chunkX;
            row.chunkZ = first.chunkZ;
            row.flags = key.lod ? kFlagLod : 0u;
            row.minX = first.minX;
            row.minZ = first.minZ;
            row.maxX = first.maxX;
            row.maxZ = first.maxZ;
            row.minY = first.minY;
            row.maxY = first.maxY;
            for (uint32_t i = e.start; i < e.start + e.size; i++) {
                row.minY = std::min(row.minY, mirror[i].minY);
                row.maxY = std::max(row.maxY, mirror[i].maxY);
            }
            rows.push_back(row);
        }
        if (rows.size() > chunkTableCapacity) {
            uint32_t size = chunkTableCapacity;
            while (size < rows.size())
                size *= 2;
            Drop(*gpu, chunkTable);
            chunkTable = MakeBuffer(*gpu, uint64_t{size} * sizeof(ChunkRow),
                                    conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst,
                                    sizeof(ChunkRow), "terrain chunk table");
            chunkTableCapacity = size;
            groupsDirty = true;
        }
        chunkRows = static_cast<uint32_t>(rows.size());
        if (!rows.empty())
            gpu->WriteBuffer(chunkTable, conduit::state::shader_read_other, 0, rows.data(),
                             rows.size() * sizeof(ChunkRow));
        chunkTableDirty = false;
    }

    void GpuTerrain::SkipSelection() {
        occlusionTuner.Reset();
        occlusionProbe.Reset();
        // The next GPU frame rebuilds from the authoritative mesh store;
        // do not accumulate an unbounded edit history while CPU selection runs.
        if (!meshes)
            return;
        meshes->TrackChanges(true);
        resync = true;
        cacheValid = false;
    }

    bool GpuTerrain::Prepare(const FrameInput& in) {
        prepared = false;
        occluding = false;
        nearFirst = false;
        shadowPending = false;
        reusedEarly = earlyRecorded = false;
        if (!ready)
            return false;
        const auto api = gpu->Api();
        // Native Vulkan and DX12 support signed baseVertex in indirect draws.
        // The null backend uses the same layout for integration tests.
        localIndices =
            (api == conduit::api::d3d12 || api == conduit::api::vulkan || api == conduit::api::none) &&
            !meshes->Empty() && meshes->EnsureLocalPattern();
        stats.uploadedRecords = stats.rebuiltChunks = stats.hizDispatches = stats.hizGroupBuilds = 0;
        if (hizGroup && hizGroupTextureEpoch != gpu->TextureLifetimeEpoch())
            ReleaseHizGroup();
        if (resync || layoutDirty || groupsDirty || currentCull.meshEpoch != meshes->MeshEpoch())
            cacheValid = false;
        SyncChunks();
        if (!ready)
            return false;
        if (highWater > recordCapacity && !EnsureRecordCapacity(highWater)) {
            ready = false;
            return false;
        }
        const bool trim = std::exchange(trimRequested, false);
        if (ShouldCompactRecords(highWater, liveRecords, trim) || (trim && !caveFree.empty())) {
            CompactRecords();
            if (!ready)
                return false;
        }
        if (trim) {
            if (!EnsureRecordCapacity(highWater, true) || !EnsureCaveCapacity(caveHigh, true)) {
                ready = false;
                return false;
            }
            layoutDirty = true;
        }
        if (!dirtyRanges.empty()) {
            std::ranges::sort(dirtyRanges);
            uint32_t from = dirtyRanges[0].first, to = from + dirtyRanges[0].second;
            for (size_t i = 1; i < dirtyRanges.size(); i++) {
                const uint32_t a = dirtyRanges[i].first, b = a + dirtyRanges[i].second;
                if (a <= to + 64) {
                    to = std::max(to, b);
                    continue;
                }
                if (from < highWater)
                    UploadRange(from, std::min(to, highWater) - from);
                from = a;
                to = b;
            }
            if (from < highWater)
                UploadRange(from, std::min(to, highWater) - from);
            dirtyRanges.clear();
        }
        const uint32_t hardwareLimit = gpu->Caps().limits.max_indirect_draw_count;
        if (layoutDirty || static_cast<uint32_t>(meshes->Pages() * kLayers.size()) != bucketCount ||
            bucketNeed.size() != bucketCount) {
            // Validate before growing an allocation. Stable layouts already
            // check the same hardware limit together with capacity below.
            if (std::ranges::any_of(bucketNeed, [&](uint32_t n) {
                    return n > hardwareLimit;
                }))
                return false;
            Layout();
        }
        if (!ready || !commandsEarly || !commandsLate || !commandsShadow)
            return false;
        // Counted draws cannot be split blindly: their count is a single GPU value.
        // Fall back to CPU selection rather than clamp away visible geometry.
        const uint32_t limit = hardwareLimit;
        for (uint32_t b = 0; b < bucketCount; ++b)
            if (!submission::CountFits(bucketNeed[b], bucketCap[b], limit))
                return false;
        if (graphPipeline && chunkTableDirty)
            UploadChunkTable();
        if (in.caveCulling && caveBuilt != meshes->CaveEpoch()) {
            UploadCave();
            caveBuilt = meshes->CaveEpoch();
        }
        // Estimate visible work, not the entire resident terrain (which may
        // mostly be behind the camera). Amortize the CPU probe across frames.
        if (in.adaptiveOcclusion && in.occlusion) {
            TerrainProbeKey key;
            std::memcpy(key.planes.data(), in.frustum.planes, sizeof(in.frustum.planes));
            std::copy_n(in.camera, 3, key.camera.begin());
            key.meshEpoch = meshes->MeshEpoch();
            key.caveEpoch = meshes->CaveEpoch();
            key.radius = in.cullRadius;
            key.faces = in.faceCull;
            key.cave = in.caveCulling;
            if (occlusionProbe.NeedsProbe(key))
                candidateIndices = RunReference(in, in.faceCull, false).indices;
        } else
            occlusionProbe.Reset();
        const bool worthwhile =
            !in.adaptiveOcclusion || TerrainOcclusionWorthwhile(true, heuristicOcclusion, candidateIndices,
                                                                in.depthWidth, in.depthHeight);
        heuristicOcclusion = worthwhile;
        const bool eligible = in.occlusion && in.depthWidth >= 8 && in.depthHeight >= 8;
        OcclusionScene scene;
        if (eligible && in.measureOcclusion) {
            for (int col = 0; col < 4; ++col)
                for (int row = 0; row < 4; ++row)
                    scene.clip[col * 4 + row] = in.clipFromWorld[col][row];
            std::copy_n(in.camera, 3, scene.camera.begin());
            scene.meshEpoch = meshes->MeshEpoch();
            scene.caveEpoch = meshes->CaveEpoch();
            scene.width = in.depthWidth;
            scene.height = in.depthHeight;
            scene.radius = in.cullRadius;
            scene.faces = in.faceCull;
            scene.cave = in.caveCulling;
        }
        const bool selected =
            occlusionTuner.Select(scene, eligible && in.measureOcclusion && worthwhile, worthwhile);
        occluding = eligible && selected && EnsureHiz(in.depthWidth, in.depthHeight);
        if (eligible && selected && !occluding)
            occlusionTuner.Reset();
        if (in.adaptiveOcclusion && in.occlusion && (!occlusionReported || occluding != occlusionActive)) {
            Log("render", "adaptive occlusion {} ({} candidate indices, {}x{} depth)",
                occluding ? "active" : "inactive", candidateIndices, in.depthWidth, in.depthHeight);
            occlusionReported = true;
        }
        occlusionActive = occluding;
        // One extra counted draw per occupied solid page is worthwhile only
        // once there are enough records to create significant depth overdraw.
        nearFirst = highWater >= 512 &&
                    (api == conduit::api::d3d12 || api == conduit::api::vulkan || api == conduit::api::none);
        // Skip near/far submissions that cannot receive a command this frame.
        if (nearFirst)
            nearPlan.Build(std::span<const Record>(mirror.data(), std::min<size_t>(highWater, mirror.size())),
                           in.camera, bucketCount, static_cast<uint32_t>(kLayers.size()),
                           static_cast<uint32_t>(LayerSlot(RenderLayer::Solid)));
        if (groupsDirty)
            RebuildGroups();
        frameSlot = gpu->FrameSlot();
        if (frameSlot >= groups.size() || !groups[frameSlot])
            return false;

        Params p{};
        std::memcpy(p.planes, in.frustum.planes, sizeof(p.planes));
        p.camera[0] = in.camera[0];
        p.camera[1] = in.camera[1];
        p.camera[2] = in.camera[2];
        p.camera[3] = kFaceMargin;
        for (int row = 0; row < 4; row++)
            for (int col = 0; col < 4; col++)
                p.clipRow[row][col] = in.clipFromWorld[col][row];
        p.recordCount = highWater;
        p.cullRadius = in.cullRadius;
        p.cameraChunkX = static_cast<int32_t>(std::floor(in.camera[0] / 16.0f));
        p.cameraChunkZ = static_cast<int32_t>(std::floor(in.camera[2] / 16.0f));
        p.hizLevels = hizLevels;
        p.depthWidth = in.depthWidth;
        p.depthHeight = in.depthHeight;
        // Work graphs can reject a whole chunk without visiting its records.
        // Only regular compute guarantees that every previously visible record
        // has a fresh coarse result for the late pass.
        const bool reuseCoarse = occluding && !graphPipeline && !PERLIN_ENV("PERLIN_NO_CULL_COARSE_REUSE");
        p.options = (in.faceCull ? kOptFaces : 0u) | (in.caveCulling ? kOptCave : 0u) |
                    (occluding ? kOptHiz : 0u) | (localIndices ? kOptLocalIndices : 0u) |
                    (nearFirst ? kOptNearFirst : 0u) | (reuseCoarse ? kOptReuseCoarse : 0u);
        std::memcpy(p.hizOffsets, hizOffsets.data(), sizeof(p.hizOffsets));
        static_assert(sizeof(p) == sizeof(currentCull.params));
        std::memcpy(currentCull.params.data(), &p, sizeof(p));
        currentCull.meshEpoch = meshes->MeshEpoch();
        currentCull.caveEpoch = meshes->CaveEpoch();
        currentCull.commands = commandsEarly;
        currentCull.count = counts;
        currentCull.buckets = bucketCount;
        // Keep the mapped constants current even if a later shadow request
        // invalidates reuse. This is just 272 bytes, not a GPU dispatch.
        std::memcpy(paramMaps[frameSlot], &p, sizeof(p));
        gpu->Dev().flush(paramBuffers[frameSlot], 0, sizeof(p));
        depthW = in.depthWidth;
        depthH = in.depthHeight;

        stats.records = highWater;
        stats.liveChunks = static_cast<uint32_t>(entries.size());
        stats.recordCapacity = recordCapacity;
        stats.buckets = bucketCount;
        stats.commandCapacity = commandCapacity;
        stats.occlusion = occluding;
        prepared = highWater > 0 && bucketCount > 0;
        return prepared;
    }

    bool GpuTerrain::TryRecordEarlyAsync() {
        if (!prepared || (cacheValid && !occluding && !shadowPending && currentCull == cachedCull) ||
            graphPipeline || frameSlot >= paramBuffers.size())
            return false;
        // Include every storage resource bound to the cull shader, even those
        // only used by the later occlusion or shadow phases. The frame chain
        // orders early compute after the previous graphics/late cull and before
        // the current indirect consumers. Never duplicate visibility history.
        const std::array resources{recordBuffer, bucketBuffer,  caveBuffer,
                                   visibility,   commandsEarly, commandsLate,
                                   counts,       hiz,           paramBuffers[frameSlot],
                                   chunkTable,   commandsShadow};
        auto* list = gpu->AcquireTerrainCompute(resources, highWater);
        if (!list)
            return false;
        RecordEarly(*list);
        return gpu->SubmitTerrainCompute(*list);
    }

    void GpuTerrain::RecordEarly(conduit::command_list& list) {
        if (!prepared)
            return;
        if (cacheValid && !occluding && !shadowPending && currentCull == cachedCull) {
            reusedEarly = true;
            return;
        }
        cacheValid = false;
        earlyRecorded = true;
        list.begin_debug_label("terrain cull", 0xFF40C040u);
        const conduit::buffer_barrier toClear[] = {
            {counts, conduit::state::indirect_argument, conduit::state::copy_dst},
            {commandsEarly, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsLate, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsShadow, conduit::state::indirect_argument, conduit::state::shader_write},
        };
        list.barrier({}, toClear);
        list.fill_buffer(counts, 0, uint64_t{bucketCount} * 4 * 4, 0);
        const conduit::buffer_barrier toWrite[] = {
            {counts, conduit::state::copy_dst, conduit::state::shader_write},
        };
        list.barrier({}, toWrite);
        list.uav_barrier(visibility);
        CullPush push{occluding ? 1u : 0u, bucketCount, 0u, chunkRows};
        push.pad0 = commandCapacity;
        const bool usedGraph = graphPipeline && chunkRows;
        if (usedGraph) {
            struct {
                uint32_t grid, chunkCount;
            } entry{(chunkRows + 63) / 64, chunkRows};
            list.set_pipeline(graphPipeline);
            list.set_bind_group(0, groups[frameSlot]);
            list.push_constants(&push, sizeof push);
            list.dispatch_graph(&entry, 1, sizeof entry);
        } else {
            list.set_pipeline(cullPipeline);
            list.set_bind_group(0, groups[frameSlot]);
            list.push_constants(&push, sizeof push);
            list.dispatch((highWater + 63) / 64, 1, 1);
        }
        if (shadowPending && shadowEnd > shadowFirst) {
            CullPush shadowPush{3u, bucketCount, 0u, chunkRows};
            shadowPush.sliceFirst = shadowFirst;
            shadowPush.sliceEnd = shadowEnd;
            std::memcpy(shadowPush.planes, shadowPlanes, sizeof(shadowPlanes));
            // The normal compute path leaves this exact pipeline and group
            // bound. Only the work-graph path requires switching them.
            if (usedGraph) {
                list.set_pipeline(cullPipeline);
                list.set_bind_group(0, groups[frameSlot]);
            }
            list.push_constants(&shadowPush, sizeof shadowPush);
            list.dispatch((shadowEnd - shadowFirst + 63) / 64, 1, 1);
        }
        const conduit::buffer_barrier toDraw[] = {
            {counts, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsEarly, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsShadow, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsLate, conduit::state::shader_write, conduit::state::indirect_argument},
        };
        list.barrier({}, std::span(toDraw, occluding ? 3u : 4u));
        list.end_debug_label();
    }

    void GpuTerrain::CommitFrame() {
        // Called only after the final graphics submission. Indirect buffers
        // stay in indirect_argument state and subsequent graphics submissions
        // are ordered. Shadow/HiZ passes may mutate the same buffers.
        cacheValid = prepared && !occluding && !shadowPending && (earlyRecorded || reusedEarly);
        if (cacheValid)
            cachedCull = currentCull;
    }

    void GpuTerrain::RecordLate(conduit::command_list& list, conduit::texture_handle depth) {
        if (!prepared || !occluding)
            return;
        list.begin_debug_label("terrain occlusion", 0xFF4080C0u);
        bool built = false;
        if (depth) {
            gpu->Transition(list, depth, conduit::state::depth_read_sampled);
            const auto group = HizGroup(depth);
            if (group) {
                list.set_pipeline(hizPipeline);
                list.set_bind_group(0, group);
                uint32_t sw = depthW, sh = depthH;
                for (uint32_t level = 0; level < hizLevels;) {
                    const uint32_t dw = std::max(1u, (sw + 1) / 2), dh = std::max(1u, (sh + 1) / 2);
                    const uint32_t batch = std::min(4u, hizLevels - level);
                    HizPush push{sw,    sh, dw, dh, level ? hizOffsets[level - 1] : 0u, level == 0 ? 1u : 0u,
                                 batch, 0,  {}};
                    std::copy_n(hizOffsets.data() + level, batch, push.dstOffsets);
                    list.push_constants(&push, sizeof push);
                    list.dispatch((dw + 7) / 8, (dh + 7) / 8, 1);
                    ++stats.hizDispatches;
                    list.uav_barrier(hiz);
                    sw = ((sw - 1) >> batch) + 1;
                    sh = ((sh - 1) >> batch) + 1;
                    level += batch;
                }
                built = true;
            }
        }
        const conduit::buffer_barrier toWrite[] = {
            {counts, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsEarly, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsShadow, conduit::state::indirect_argument, conduit::state::shader_write},
        };
        // The same shader binds all output UAVs, even when late mode selects
        // only commandsLate. Keep DX12's descriptor states valid; restore the
        // early/shadow streams after the dispatch for subsequent consumers.
        const bool dx12 = gpu->Api() == conduit::api::d3d12;
        list.barrier({}, std::span(toWrite, dx12 ? 3u : 1u));
        list.uav_barrier(visibility);
        list.set_pipeline(cullPipeline);
        list.set_bind_group(0, groups[frameSlot]);
        const CullPush push{2u, bucketCount, built ? 1u : 0u, chunkRows};
        list.push_constants(&push, sizeof push);
        list.dispatch((highWater + 63) / 64, 1, 1);
        const conduit::buffer_barrier toDraw[] = {
            {counts, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsLate, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsEarly, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsShadow, conduit::state::shader_write, conduit::state::indirect_argument},
        };
        list.barrier({}, std::span(toDraw, dx12 ? 4u : 2u));
        list.end_debug_label();
    }

    void GpuTerrain::CullShadows(const float planes[6][4], uint32_t slice, uint32_t slices) {
        if (!prepared || !slices)
            return;
        std::memcpy(shadowPlanes, planes, sizeof(shadowPlanes));
        shadowFirst = static_cast<uint32_t>(uint64_t{highWater} * slice / slices);
        shadowEnd = static_cast<uint32_t>(uint64_t{highWater} * (slice + 1) / slices);
        shadowPending = true;
    }

    void GpuTerrain::ShadowDraws(RenderLayer layer, std::vector<Draw>& out) const {
        out.clear();
        const int li = LayerSlot(layer);
        if (!prepared || !shadowPending || li < 0)
            return;
        for (uint32_t b : activeBuckets[static_cast<size_t>(li)]) {
            Draw d;
            d.page = b / static_cast<uint32_t>(kLayers.size());
            d.commandOffset = uint64_t{bucketBase[b]} * kCommandBytes;
            d.maxDraws = submission::DrawBound(bucketNeed[b], bucketCap[b]);
            d.countOffset = (uint64_t{bucketCount} * 2 + b) * 4;
            out.push_back(d);
        }
    }

    void GpuTerrain::Draws(RenderLayer layer, bool late, std::vector<Draw>& out) const {
        out.clear();
        const int li = LayerSlot(layer);
        if (!prepared || li < 0 || (late && !occluding))
            return;
        const bool split = nearFirst && !late && layer == RenderLayer::Solid;
        const auto append = [&](bool nearStream) {
            for (uint32_t b : activeBuckets[static_cast<size_t>(li)]) {
                if (split && !(nearStream ? nearPlan.Near(b) : nearPlan.Far(b)))
                    continue;
                Draw d;
                d.page = b / static_cast<uint32_t>(kLayers.size());
                d.commandOffset =
                    (uint64_t{bucketBase[b]} + (nearStream ? commandCapacity : 0u)) * kCommandBytes;
                d.maxDraws = submission::DrawBound(bucketNeed[b], bucketCap[b]);
                d.countOffset = (uint64_t{nearStream ? 3u * bucketCount : late ? bucketCount : 0u} + b) * 4;
                out.push_back(d);
            }
        };
        // All near opaque pages precede all far pages. Cutout and late
        // streams retain their original ordering and counter layout.
        if (split)
            append(true);
        append(false);
    }

    GpuTerrain::Reference GpuTerrain::RunReference(const FrameInput& in, bool faces,
                                                   bool countCommands) const {
        Reference out;
        std::vector<uint32_t> fallback;
        std::span<const uint32_t> bySlot;
        if (in.caveCulling) {
            // Prepare has already synchronized these masks. The adaptive GPU
            // work probe can use that same data instead of rebuilding it.
            if (caveBuilt == meshes->CaveEpoch() && caveHigh <= caveBits.size()) {
                bySlot = std::span<const uint32_t>(caveBits).first(caveHigh);
            } else {
                // Standalone/debug callers may query before Prepare.
                fallback.assign(caveHigh, ~0u);
                for (const auto& [key, e] : entries) {
                    if (key.lod || e.caveSlot >= fallback.size())
                        continue;
                    const auto c = meshes->ChunkMap().find(key.key);
                    if (c != meshes->ChunkMap().end())
                        fallback[e.caveSlot] = c->second.secVis;
                }
                bySlot = fallback;
            }
        }
        const int camX = static_cast<int>(std::floor(in.camera[0] / 16.0f));
        const int camZ = static_cast<int>(std::floor(in.camera[2] / 16.0f));
        for (uint32_t i = 0; i < highWater; i++) {
            const Record& r = mirror[i];
            if (r.bucket == ~0u)
                continue;
            if (!(r.flags & kFlagLod) && in.cullRadius > 0) {
                if (!InJavaViewDistance(camX, camZ, r.chunkX, r.chunkZ, in.cullRadius))
                    continue;
            }
            if (in.caveCulling && r.caveSlot < bySlot.size() && r.caveBit < 32 &&
                !(bySlot[r.caveSlot] & (1u << r.caveBit)))
                continue;
            if (!in.frustum.Visible(r.minX, r.minY, r.minZ, r.maxX, r.maxY, r.maxZ))
                continue;
            const uint32_t mask = faces ? VisibleFaces(r, in.camera, kFaceMargin) : 0x7Fu;
            if (!countCommands) {
                uint64_t visible = TerrainRecordTotal(r.flags);
                if (!visible || (TerrainRecordMask(r.flags) & mask) != TerrainRecordMask(r.flags)) {
                    visible = 0;
                    for (uint32_t g = 0; g < kFaceGroups; ++g)
                        if (mask & (1u << g))
                            visible += r.faces[g];
                }
                out.indices += visible;
                out.sections += visible != 0;
                continue;
            }
            uint32_t first[4], count[4];
            const uint32_t runs = Runs(r, mask, first, count);
            if (!runs)
                continue;
            out.sections++;
            for (uint32_t k = 0; k < runs; k++) {
                out.commands += localIndices ? LocalRunCount(count[k]) : 1;
                out.indices += count[k];
            }
        }
        return out;
    }

}
