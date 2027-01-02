#include "client/systems/renderer/gpu/device/IndirectPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainTiles.hpp"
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
        constexpr uint32_t kFlagLod = 1u;
        constexpr uint32_t kOptFaces = 1u, kOptCave = 2u, kOptHiz = 4u, kOptReuseCoarse = 32u;
        constexpr uint32_t kOptFineDepth = 128u, kOptPackedCorners = 256u, kOptOrdered = 1024u;
        constexpr uint32_t kOrderedRecords = 256;
        constexpr float kFaceMargin = 0.5f;
        bool BucketFrustumEnabled() {
            static const bool enabled = !PERLIN_ENV("PERLIN_NO_BUCKET_FRUSTUM");
            return enabled;
        }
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
        using Row = std::array<uint32_t, 12>;
        static thread_local std::vector<Row> rows;
        rows.clear();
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
            row.minY = e.lo[1];
            row.maxY = e.hi[1];
            rows.push_back(std::bit_cast<Row>(row));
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
            previousChunks.clear();
            groupsDirty = true;
        }
        chunkRows = static_cast<uint32_t>(rows.size());
        submission::DirtySpans(std::span<const Row>(rows), std::span<const Row>(previousChunks), 0,
                               [&](size_t start, size_t count) {
                                   gpu->WriteBuffer(chunkTable, conduit::state::shader_read_other,
                                                    start * sizeof(Row), rows.data() + start,
                                                    count * sizeof(Row));
                               });
        previousChunks.swap(rows);
        chunkTableDirty = false;
    }

    void GpuTerrain::SkipSelection() {
        occlusionTuner.CancelTrial();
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
        skippingFaces = false;
        if (!ready)
            return false;
        const auto api = gpu->Api();
        const auto policy = IndirectPolicy(gpu->Caps().adapter);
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
        // Normal compute and work graphs never consume binding 9 together.
        static const bool allowTiles = !PERLIN_ENV("PERLIN_NO_TERRAIN_TILES");
        const bool useTiles =
            allowTiles && !graphPipeline && highWater >= policy.tile_records &&
            (api == conduit::api::d3d12 || api == conduit::api::vulkan || api == conduit::api::none);
        const uint32_t tiles = (highWater + 31) / 32;
        if (!useTiles)
            tilesValid = false;
        if (!tilesValid)
            previousTiles.clear();
        if (useTiles && tiles > chunkTableCapacity) {
            tilesValid = false;
            const uint32_t size = (recordCapacity + 31) / 32;
            auto replacement = MakeBuffer(*gpu, uint64_t{size} * sizeof(TerrainTile),
                                          conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst,
                                          sizeof(TerrainTile), "terrain tile bounds");
            if (replacement) {
                Drop(*gpu, chunkTable);
                chunkTable = replacement;
                chunkTableCapacity = size;
                groupsDirty = true;
            }
        }
        uint32_t nextTile = 0;
        auto uploadTiles = [&](uint32_t first, uint32_t end) {
            using Row = std::array<uint32_t, 12>;
            // Ranges are sorted. Build each affected tile once from the
            // final CPU mirror, even when several edits share it.
            const uint32_t begin = std::max(first / 32, nextTile);
            const uint32_t stop = (end + 31) / 32;
            if (begin >= stop)
                return true;
            nextTile = stop;
            const auto known = tilesValid ? previousTiles.size() : 0;
            if (previousTiles.size() < stop)
                previousTiles.resize(stop);
            const std::span<const Record> all(mirror.data(), highWater);
            const auto send = [&](unsigned from, unsigned to) {
                if (from == to)
                    return true;
                auto* dest =
                    gpu->StageBuffer(chunkTable, conduit::state::shader_read_other,
                                     uint64_t{from} * sizeof(Row), uint64_t{to - from} * sizeof(Row));
                if (!dest)
                    return false;
                std::memcpy(dest, previousTiles.data() + from, size_t{to - from} * sizeof(Row));
                return true;
            };
            unsigned start = begin;
            for (uint32_t i = begin; i < stop; ++i) {
                const auto tile = BuildTerrainTile(all.subspan(i * 32, std::min(32u, highWater - i * 32)));
                const auto row = std::bit_cast<Row>(tile);
                if (i < known && previousTiles[i] == row) {
                    if (!send(start, i))
                        return false;
                    start = i + 1;
                } else {
                    previousTiles[i] = row;
                }
            }
            return send(start, stop);
        };
        const bool rebuildTiles = useTiles && !tilesValid && tiles <= chunkTableCapacity;
        auto upload = [&](uint32_t first, uint32_t end) {
            UploadRange(first, end - first);
            if (tilesValid)
                tilesValid = uploadTiles(first, end);
        };
        const bool recordChanges = !dirtyRanges.empty();
        if (recordChanges) {
            nearPlan.Invalidate();
            shadowPlan.Invalidate();
            if (!std::ranges::is_sorted(dirtyRanges))
                std::ranges::sort(dirtyRanges);
            uint32_t from = dirtyRanges[0].first, to = from + dirtyRanges[0].second;
            for (size_t i = 1; i < dirtyRanges.size(); i++) {
                const uint32_t a = dirtyRanges[i].first, b = a + dirtyRanges[i].second;
                // Do not send the unmodified records between edits.
                if (a <= to) {
                    to = std::max(to, b);
                    continue;
                }
                if (from < highWater)
                    upload(from, std::min(to, highWater));
                from = a;
                to = b;
            }
            if (from < highWater)
                upload(from, std::min(to, highWater));
            dirtyRanges.clear();
        }
        if (rebuildTiles) {
            previousTiles.clear();
            tilesValid = uploadTiles(0, highWater);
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
        if (in.caveCulling && (cavePending || caveBuilt != meshes->CaveEpoch()))
            UploadCave();
        // Estimate visible work, not the entire resident terrain (which may
        // mostly be behind the camera). Amortize the CPU probe across frames.
        // A sparse lobby on a discrete GPU can pay for a full depth
        // pyramid and a second terrain pass just to reject a few faces.
        // The small-scene estimate also works while timestamp trials are
        // suspended. Explicit overrides and large discrete scenes stay as-is.
        const bool probeDiscrete = !in.adaptiveOcclusion && (in.probeOcclusion || in.measureOcclusion) &&
                                   liveRecords <= 2048 &&
                                   (api == conduit::api::vulkan || api == conduit::api::d3d12);
        auto* secondary = gpu->ProbeAdapter();
        const auto estimate = secondary ? secondary->Poll() : std::optional<uint64_t>{};
        const bool remote = secondary && secondary->Healthy() &&
                            (in.adaptiveOcclusion || in.probeOcclusion) && highWater && in.occlusion;
        if (remote && estimate)
            candidateIndices = *estimate;
        if (remote != usingSecondaryProbe) {
            occlusionProbe.Reset();
            usingSecondaryProbe = remote;
            if (remote)
                candidateIndices = uint64_t{liveRecords} * 96;
        }
        const bool probe = in.adaptiveOcclusion || probeDiscrete || remote;
        if (probe && in.occlusion) {
            TerrainProbeKey key;
            std::memcpy(key.planes.data(), in.frustum.planes, sizeof(in.frustum.planes));
            std::copy_n(in.camera, 3, key.camera.begin());
            key.meshEpoch = meshes->MeshEpoch();
            key.caveEpoch = meshes->CaveEpoch();
            key.radius = in.cullRadius;
            key.faces = in.faceCull;
            key.cave = in.caveCulling;
            if (occlusionProbe.NeedsProbe(key)) {
                if (remote) {
                    SecondaryProbe::Params params{};
                    std::memcpy(params.planes, in.frustum.planes, sizeof(params.planes));
                    std::copy_n(in.camera, 3, params.camera);
                    params.camera[3] = in.faceCull ? kFaceMargin : -1.0f;
                    params.center[0] = static_cast<int32_t>(std::floor(in.camera[0] / 16.0f));
                    params.center[1] = static_cast<int32_t>(std::floor(in.camera[2] / 16.0f));
                    params.radius = in.cullRadius;
                    secondary->Submit(std::span<const Record>(mirror.data(), highWater), params);
                } else {
                    candidateIndices = RunReference(in, in.faceCull, false).indices;
                }
            }
        } else
            occlusionProbe.Reset();
        const bool worthwhile =
            !probe || TerrainOcclusionWorthwhile(in.adaptiveOcclusion, heuristicOcclusion, candidateIndices,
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
            scene.work = probe ? candidateIndices : liveRecords;
            scene.adaptive = probe;
            scene.faces = in.faceCull;
            scene.cave = in.caveCulling;
        }
        const bool selected =
            occlusionTuner.Select(scene, eligible && in.measureOcclusion && (worthwhile || probeDiscrete),
                                  worthwhile && !in.unprovenOcclusion);
        occluding = eligible && selected && EnsureHiz(in.depthWidth, in.depthHeight);
        forwardDepth = in.forwardDepth;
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
        nearFirst = highWater >= policy.split_records &&
                    (api == conduit::api::d3d12 || api == conduit::api::vulkan || api == conduit::api::none);
        // Rebuild bounds only when records or the bucket layout change. Keep
        // the GPU's own section tests authoritative; reject only empty streams.
        const auto records =
            std::span<const Record>(mirror.data(), std::min<size_t>(highWater, mirror.size()));
        const auto layers = static_cast<uint32_t>(kLayers.size());
        const auto solid = static_cast<uint32_t>(LayerSlot(RenderLayer::Solid));
        const bool spatial = nearFirst && entries.size() >= 1024;
        const bool native = api == conduit::api::d3d12 || api == conduit::api::vulkan;
        const bool limitPages = native && !graphPipeline && BucketFrustumEnabled();
        const bool refinePages = limitPages && !LimitedIndirectBudget(gpu->Caps().adapter) &&
                            !meshes->UnderMemoryPressure();
        const bool limitCommands = limitPages && (api == conduit::api::d3d12 || refinePages);
        if (recordChanges || !BucketFrustumEnabled()) {
            if (spatial)
                nearPlan.BuildSpatial(records, nearGrid, in.camera, bucketCount, layers, solid);
            else
                nearPlan.BuildUncached(records, entries, in.camera, bucketCount, layers, solid, nearFirst);
        } else {
            if (!nearPlan.Matches(records.size(), bucketCount, layers, solid, spatial)) {
                if (spatial)
                    nearPlan.RebuildSpatial(nearGrid, records.size(), bucketCount, layers, solid);
                else
                    nearPlan.Rebuild(entries, records.size(), bucketCount, layers, solid);
            }
            if (spatial)
                nearPlan.BuildSpatial(records, nearGrid, in.camera, bucketCount, layers, solid,
                                      in.frustum.planes);
            else {
                nearPlan.Update(records, in.camera, nearFirst, in.frustum.planes, limitCommands);
                nearPlan.UpdateCommandBounds(records);
            }
        }
        // Streaming frames cannot reuse the per-column plan. The incremental
        // grid also covers cutouts and views below the near/far split threshold.
        if (limitPages && (spatial || (recordChanges && (nearFirst || (refinePages && entries.size() >= 64)))))
            nearPlan.LimitByCells(nearGrid, in.frustum.planes, bucketCount, refinePages);
        static const bool allowOrder = !PERLIN_ENV("PERLIN_NO_TERRAIN_ORDER");
        const bool ordered =
            allowOrder && !graphPipeline && highWater >= kOrderedRecords &&
            (api == conduit::api::d3d12 || api == conduit::api::vulkan || api == conduit::api::none) &&
            UploadOrder(in.camera, recordChanges);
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
        compactLate = reuseCoarse && hasWorklist && lateDispatch && highWater >= 8192 &&
                      highWater <= 64u * 65535u;
        static const bool refineEdges = !PERLIN_ENV("PERLIN_NO_HIZ_EDGE_REFINEMENT");
        const bool refineDepth = occluding && policy.fuse_depth && highWater >= policy.tile_records && refineEdges;
        p.options = (in.faceCull ? kOptFaces : 0u) | (in.caveCulling ? kOptCave : 0u) |
                    (occluding ? kOptHiz : 0u) | (localIndices ? kOptLocalIndices : 0u) |
                    (nearFirst ? kOptNearFirst : 0u) | (reuseCoarse ? kOptReuseCoarse : 0u) |
                    (occluding && hizPaired ? kOptPackedCorners : 0u) | (tilesValid ? 64u : 0u) |
                    (refineDepth ? 512u : 0u) | (ordered ? kOptOrdered : 0u) |
                    (occluding && (api == conduit::api::d3d12 || refineDepth) ? kOptFineDepth : 0u);
        std::memcpy(p.hizOffsets, hizOffsets.data(), sizeof(p.hizOffsets));
        static_assert(sizeof(p) == sizeof(currentCull.params));
        std::memcpy(currentCull.params.data(), &p, sizeof(p));
        currentCull.meshEpoch = meshes->MeshEpoch();
        currentCull.caveEpoch = meshes->CaveEpoch();
        currentCull.commands = commandsEarly;
        currentCull.count = counts;
        currentCull.buckets = bucketCount;
        // Each slot has a different last submitted view. Compare against
        // cached CPU memory, never a write-combined BAR mapping.
        auto& slot = slotConstants[frameSlot];
        const auto& next = currentCull.params;
        if (!slot.valid || next != slot.bytes) {
            size_t begin = 0, end = next.size();
            if (slot.valid) {
                while (begin < end && !std::memcmp(slot.bytes.data() + begin, next.data() + begin, 16))
                    begin += 16;
                while (end > begin && !std::memcmp(slot.bytes.data() + end - 16, next.data() + end - 16, 16))
                    end -= 16;
            }
            std::memcpy(paramMaps[frameSlot] + begin, next.data() + begin, end - begin);
            gpu->Dev().flush(paramBuffers[frameSlot], begin, end - begin);
            slot.bytes = next;
            slot.valid = true;
        }
        depthW = in.depthWidth;
        depthH = in.depthHeight;

        stats.records = highWater;
        stats.liveChunks = static_cast<uint32_t>(entries.size());
        stats.recordCapacity = recordCapacity;
        stats.buckets = bucketCount;
        stats.commandCapacity = commandCapacity;
        stats.occlusion = occluding;
        prepared = highWater > 0 && bucketCount > 0;
        countFaces |= recordChanges;
        skippingFaces = prepared && occluding && in.skipHiddenFaces && !graphPipeline &&
                        api == conduit::api::vulkan && PrepareFaces();
        return prepared;
    }

    bool GpuTerrain::PrepareFaces() {
        if (faceSetup == FaceSetup::Untried) {
            faceSetup = faces.Init(*gpu) ? FaceSetup::Ready : FaceSetup::Failed;
            if (faceSetup == FaceSetup::Failed)
                faces.Shutdown();
        }
        if (faceSetup != FaceSetup::Ready)
            return false;
        if (countFaces || bucketFaces.size() != bucketCount) {
            bucketFaces.assign(bucketCount, 0);
            for (uint32_t i = 0; i < highWater; i++)
                if (const Record& record = mirror[i]; record.bucket < bucketCount)
                    for (const uint32_t indices : record.faces)
                        bucketFaces[record.bucket] += indices / 6;
            countFaces = false;
        }
        static thread_local std::vector<TerrainFaces::Page> pages;
        static thread_local std::vector<TerrainFaces::Bucket> buckets;
        pages.clear();
        buckets.clear();
        for (uint32_t p = 0; p < meshes->Pages(); p++)
            pages.push_back({meshes->Vertices(p), meshes->VertexStride(p), meshes->VertexCapacity(p) / 4});
        for (uint32_t b = 0; b < bucketCount; b++)
            buckets.push_back({b / static_cast<uint32_t>(kLayers.size()), bucketFaces[b], bucketBase[b],
                               bucketCap[b]});
        faceView.width = depthW;
        faceView.height = depthH;
        faceView.hizLevels = hizLevels;
        faceView.hizOffsets = hizOffsets;
        return faces.Prepare(pages, buckets,
                             {commandsEarly, commandsLate, counts, hiz, nearFirst ? commandCapacity : 0u,
                              localIndices});
    }

    bool GpuTerrain::UploadOrder(const float (&camera)[3], bool edited) {
        const size_t first =
            recordOrder.Update(std::span<const Record>(mirror.data(), highWater), camera, edited);
        const auto changed = recordOrder.Indices().subspan(first);
        if (changed.empty())
            return true;
        void* dest = gpu->StageBuffer(orderBuffer, conduit::state::shader_read_other,
                                      uint64_t{first} * sizeof(uint32_t), changed.size_bytes());
        if (!dest) {
            recordOrder.Clear();
            return false;
        }
        std::memcpy(dest, changed.data(), changed.size_bytes());
        return true;
    }

    bool GpuTerrain::TryRecordEarlyAsync() {
        if (!prepared || (cacheValid && !occluding && !shadowPending && currentCull == cachedCull) ||
            graphPipeline || skippingFaces || frameSlot >= paramBuffers.size())
            return false;
        // Include every storage resource bound to the cull shader, even those
        // only used by the later occlusion or shadow phases. The frame chain
        // orders early compute after the previous graphics/late cull and before
        // the current indirect consumers. Never duplicate visibility history.
        const std::array resources{recordBuffer,
                                   bucketBuffer,
                                   caveBuffer,
                                   visibility,
                                   commandsEarly,
                                   commandsLate,
                                   counts,
                                   hiz,
                                   paramBuffers[frameSlot],
                                   chunkTable,
                                   commandsShadow,
                                   orderBuffer};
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
        // Clear through the highest counter stream consumed by this frame.
        const uint64_t streams = compactLate || nearFirst ? 4u : shadowPending ? 3u : occluding ? 2u : 1u;
        list.fill_buffer(counts, 0, (uint64_t{bucketCount} * streams + (compactLate ? 4u : 0u)) * sizeof(uint32_t), 0);
        const conduit::buffer_barrier toWrite[] = {
            {counts, conduit::state::copy_dst, conduit::state::shader_write},
        };
        list.barrier({}, toWrite);
        // Only occlusion mode reads or modifies visibility history. The next
        // history consumer still orders itself after the last writer.
        if (occluding)
            list.uav_barrier(visibility);
        CullPush push{occluding ? 1u : 0u, bucketCount, 0u, chunkRows};
        push.pad0 = commandCapacity;
        push.pad1 = compactLate ? recordCapacity : 0u;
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
        if (compactLate) {
            // Copy just XYZ. The counter buffer must remain a UAV in the late
            // shader, so it cannot itself serve as the DX12 indirect argument.
            using enum conduit::state;
            const conduit::buffer_barrier copyArgs[] = {
                {counts, shader_write, copy_src},
                {lateDispatch, dispatchInitialized ? indirect_argument : undefined, copy_dst},
            };
            list.barrier({}, copyArgs);
            list.copy_buffer(lateDispatch, 0, counts, uint64_t{bucketCount} * 16 + 4,
                             sizeof(conduit::dispatch_indirect_command));
            dispatchInitialized = true;
        }
        const conduit::buffer_barrier toDraw[] = {
            {counts, compactLate ? conduit::state::copy_src : conduit::state::shader_write,
             conduit::state::indirect_argument},
            {commandsEarly, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsShadow, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsLate, conduit::state::shader_write, conduit::state::indirect_argument},
        };
        list.barrier({}, std::span(toDraw, occluding ? 3u : 4u));
        if (compactLate)
            list.barrier(conduit::buffer_barrier{lateDispatch, conduit::state::copy_dst,
                                                 conduit::state::indirect_argument});
        list.end_debug_label();
        if (skippingFaces)
            faces.RecordEarly(list, faceView);
    }

    void GpuTerrain::CommitFrame() {
        // Called only after the final graphics submission. Indirect buffers
        // stay in indirect_argument state and subsequent graphics submissions
        // are ordered. Shadow/HiZ passes may mutate the same buffers.
        cacheValid = prepared && !occluding && !shadowPending && (earlyRecorded || reusedEarly);
        if (cacheValid)
            cachedCull = currentCull;
    }

    bool GpuTerrain::RecordHiz(conduit::command_list& list, conduit::texture_handle depth, uint32_t levels) {
        if (!depth || !hizPipeline)
            return false;
        const auto group = HizGroup(depth);
        if (!group)
            return false;
        gpu->Transition(list, depth, conduit::state::depth_read_sampled);
        list.set_pipeline(hizPipeline);
        list.set_bind_group(0, group);
        uint32_t sw = hizW, sh = hizH;
        for (uint32_t level = 0; level < levels;) {
            const uint32_t dw = std::max(1u, (sw + 1) / 2), dh = std::max(1u, (sh + 1) / 2);
            const uint32_t batch = std::min(level == 0 && hizFused ? 5u : 4u, levels - level);
            // A depth gather covers 2x2 pixels. Fuse four gathers in registers before
            // exchanging data across lanes. Later batches read the regular buffer.
            const bool paired = level == 0 && hizPaired;
            HizPush push{sw,
                         sh,
                         dw,
                         dh,
                         level ? hizOffsets[level - 1] : 0u,
                         level == 0 ? (forwardDepth ? 2u : 1u) : 0u,
                         batch,
                         paired ? 1u : 0u,
                         {}};
            // Paired depth reads the texture directly. Its unused source
            // offset carries the fifth destination without changing the ABI.
            if (batch == 5)
                push.srcOffset = hizOffsets[4];
            std::copy_n(hizOffsets.data() + level, std::min(batch, 4u), push.dstOffsets);
            list.push_constants(&push, sizeof push);
            const uint32_t span = paired ? 16u : 8u;
            list.dispatch((dw + span - 1) / span, (dh + span - 1) / span, 1);
            ++stats.hizDispatches;
            if (level + batch < levels)
                list.uav_barrier(hiz);
            sw = ((sw - 1) >> batch) + 1;
            sh = ((sh - 1) >> batch) + 1;
            level += batch;
        }
        return true;
    }

    namespace {
        constexpr uint32_t kDepthProbeWarmup = 6;

        uint32_t ProbeExtent(uint32_t pixels) {
            return ((pixels - 1) >> StaticDepthGrid::shift) + 1;
        }

        size_t ProbeCellCount(uint32_t width, uint32_t height) {
            return size_t{ProbeExtent(width)} * ProbeExtent(height);
        }
    }

    const StaticDepthGrid* GpuTerrain::PrepareDepthProbe(Gpu& device, const glm::mat4& clip, glm::vec3 origin,
                                                         uint32_t width, uint32_t height, uint64_t sceneEpoch,
                                                         uint64_t coverageEpoch, bool includesCutout,
                                                         std::span<const uint16_t> changingTextures) {
        if (!width || !height || width > 4096 || height > 4096) {
            ResetDepthProbe();
            return nullptr;
        }
        gpu = &device;
        const bool same = depthProbe.clip == clip && depthProbe.origin == origin &&
                          depthProbe.width == width && depthProbe.height == height &&
                          probeSceneEpoch == sceneEpoch && coverageEpoch == probeCoverageEpoch &&
                          includesCutout == depthProbe.includesCutout;
        if (!same) {
            ResetDepthProbe();
            depthProbe.clip = clip;
            depthProbe.origin = origin;
            depthProbe.width = width;
            depthProbe.height = height;
            probeSceneEpoch = sceneEpoch;
            probeCoverageEpoch = coverageEpoch;
            depthProbe.includesCutout = includesCutout;
            depthProbe.SetChangingTextures(changingTextures);
        }
        auto& dev = device.Dev();
        if (probeSubmitted && dev.frame_number() - probeSubmitted >= device.Frames()) {
            if (!probeResultObsolete) {
                if (probeCompute) {
                    const size_t count = ProbeCellCount(width, height);
                    const size_t bytes = count * sizeof(float);
                    dev.invalidate(probeReadback, 0, bytes);
                    if (const auto* data = dev.map(probeReadback)) {
                        depthProbe.depths.resize(count);
                        std::memcpy(depthProbe.depths.data(), data, bytes);
                    }
                }
                if (probeMaskWords) {
                    const size_t pageBytes = size_t{probeMaskWords} * sizeof(uint32_t);
                    dev.invalidate(probeMaskReadback, 0, probeMaskPages * pageBytes);
                    if (const auto* data = dev.map(probeMaskReadback)) {
                        depthProbe.visibleQuads.resize(probeMaskPages);
                        for (size_t page = 0; page < probeMaskPages; ++page) {
                            auto& bits = depthProbe.visibleQuads[page];
                            bits.resize(probeMaskWords / 2);
                            std::memcpy(bits.data(), data + page * pageBytes, pageBytes);
                        }
                    }
                } else {
                    dev.invalidate(probeIdReadback, 0, uint64_t{probeRowBytes} * height);
                    if (const auto* data = dev.map(probeIdReadback))
                        for (uint32_t y = 0; y < height; ++y) {
                            const auto* row =
                                reinterpret_cast<const uint32_t*>(data + size_t{y} * probeRowBytes);
                            for (uint32_t x = 0; x < width; ++x)
                                depthProbe.SetVisibleQuad(row[x]);
                        }
                }
                const bool anyVisible = std::ranges::any_of(depthProbe.visibleQuads, [](const auto& page) {
                    return std::ranges::any_of(page, [](uint64_t mask) {
                        return mask != 0;
                    });
                });
                if (!anyVisible)
                    depthProbe.visibleQuads.clear();
            }
            probeSubmitted = 0;
        }
        if (probeStableFrames < kDepthProbeWarmup)
            ++probeStableFrames;
        return depthProbe.depths.empty() && depthProbe.visibleQuads.empty() ? nullptr : &depthProbe;
    }

    bool GpuTerrain::WantsDepthProbe() const {
        return !probeSubmitted && probeStableFrames == kDepthProbeWarmup &&
               std::chrono::steady_clock::now() - probeQuietSince >= std::chrono::milliseconds(125);
    }

    void GpuTerrain::ResetDepthProbe() {
        probeStableFrames = 0;
        probeQuietSince = std::chrono::steady_clock::now();
        depthProbe.depths.clear();
        depthProbe.visibleQuads.clear();
        if (probeSubmitted)
            probeResultObsolete = true;
    }

    bool GpuTerrain::RecordDepthCells(conduit::command_list& list, conduit::texture_handle depth) {
        if (!CreateDepthCellsPipeline())
            return false;
        auto& dev = gpu->Dev();
        const uint64_t bytes = ProbeCellCount(depthProbe.width, depthProbe.height) * sizeof(float);
        const auto* oldCells = probeCells ? dev.get_desc(probeCells) : nullptr;
        if (!oldCells || oldCells->size < bytes) {
            Drop(*gpu, probeCells);
            probeCells =
                MakeBuffer(*gpu, bytes, conduit::buffer_usage::storage | conduit::buffer_usage::copy_src,
                           sizeof(float), "terrain depth cells");
        }
        const auto* oldReadback = probeReadback ? dev.get_desc(probeReadback) : nullptr;
        if (!oldReadback || oldReadback->size < bytes) {
            Drop(*gpu, probeReadback);
            conduit::buffer_desc readback;
            readback.size = bytes;
            readback.usage = conduit::buffer_usage::copy_dst;
            readback.memory = conduit::memory_class::readback;
            readback.name = "terrain depth cell readback";
            probeReadback = dev.create_buffer(readback);
        }
        if (!probeCells || !probeReadback)
            return false;
        conduit::bind_group_entry output{}, input{};
        output.buffer = {probeCells, 0, bytes};
        input.texture.texture = depth;
        conduit::bind_group_desc groupDesc;
        groupDesc.layout = probeLayout;
        groupDesc.entries = std::span(&output, 1);
        groupDesc.per_frame = true;
        groupDesc.name = "terrain depth cells output";
        const auto group = dev.create_bind_group(groupDesc);
        groupDesc.layout = probeTextureLayout;
        groupDesc.entries = std::span(&input, 1);
        groupDesc.name = "terrain depth cells source";
        const auto texture = dev.create_bind_group(groupDesc);
        if (!group || !texture)
            return false;
        gpu->Transition(list, depth, conduit::state::depth_read_sampled);
        list.set_pipeline(probePipeline);
        list.set_bind_group(0, group);
        list.set_bind_group(1, texture);
        list.dispatch(ProbeExtent(depthProbe.width), ProbeExtent(depthProbe.height), 1);
        const conduit::buffer_barrier toCopy{probeCells, conduit::state::shader_write,
                                             conduit::state::copy_src};
        list.barrier({}, std::span(&toCopy, 1));
        list.copy_buffer(probeReadback, 0, probeCells, 0, bytes);
        const conduit::buffer_barrier toWrite{probeCells, conduit::state::copy_src,
                                              conduit::state::shader_write};
        list.barrier({}, std::span(&toWrite, 1));
        return true;
    }

    bool GpuTerrain::RecordVisibilityMask(conduit::command_list& list, conduit::texture_handle ids,
                                          uint32_t pages, uint32_t pageWords) {
        const uint64_t bytes = uint64_t{pages} * pageWords * sizeof(uint32_t);
        if (!bytes || bytes > (8u << 20) || !CreateVisibilityMaskPipeline())
            return false;
        auto& dev = gpu->Dev();
        const auto* old = probeMaskBuffer ? dev.get_desc(probeMaskBuffer) : nullptr;
        const bool reuse = old && old->size >= bytes;
        if (!reuse) {
            Drop(*gpu, probeMaskBuffer);
            probeMaskBuffer = MakeBuffer(*gpu, bytes,
                                         conduit::buffer_usage::storage | conduit::buffer_usage::copy_src |
                                             conduit::buffer_usage::copy_dst,
                                         sizeof(uint32_t), "terrain visible quads mask");
        }
        const auto* readback = probeMaskReadback ? dev.get_desc(probeMaskReadback) : nullptr;
        if (!readback || readback->size < bytes) {
            Drop(*gpu, probeMaskReadback);
            conduit::buffer_desc desc;
            desc.size = bytes;
            desc.usage = conduit::buffer_usage::copy_dst;
            desc.memory = conduit::memory_class::readback;
            desc.name = "terrain visible quads mask readback";
            probeMaskReadback = dev.create_buffer(desc);
        }
        constexpr uint64_t argBytes = 4 * sizeof(uint32_t);
        const auto args = gpu->Ring(argBytes, std::max(16u, gpu->Caps().limits.uniform_buffer_alignment));
        if (!probeMaskBuffer || !probeMaskReadback || !args.data)
            return false;
        const std::array values{depthProbe.width, depthProbe.height, pageWords, pages};
        std::memcpy(args.data, values.data(), argBytes);
        conduit::bind_group_entry buffers[2]{}, input{};
        buffers[0].buffer = {probeMaskBuffer, 0, bytes};
        buffers[1].binding = 1;
        buffers[1].buffer = {args.buffer, args.offset, argBytes};
        input.texture.texture = ids;
        conduit::bind_group_desc groupDesc;
        groupDesc.layout = probeMaskLayout;
        groupDesc.entries = buffers;
        groupDesc.per_frame = true;
        groupDesc.name = "terrain visibility mask output";
        const auto group = dev.create_bind_group(groupDesc);
        groupDesc.layout = probeMaskTextureLayout;
        groupDesc.entries = std::span(&input, 1);
        groupDesc.name = "terrain visibility mask source";
        const auto texture = dev.create_bind_group(groupDesc);
        if (!group || !texture)
            return false;

        gpu->Transition(list, ids, conduit::state::shader_read);
        const conduit::buffer_barrier toFill{probeMaskBuffer,
                                             reuse ? conduit::state::copy_src : conduit::state::undefined,
                                             conduit::state::copy_dst};
        list.barrier({}, std::span(&toFill, 1));
        list.fill_buffer(probeMaskBuffer, 0, bytes, 0);
        const conduit::buffer_barrier toWrite{probeMaskBuffer, conduit::state::copy_dst,
                                              conduit::state::shader_write};
        list.barrier({}, std::span(&toWrite, 1));
        list.set_pipeline(probeMaskPipeline);
        list.set_bind_group(0, group);
        list.set_bind_group(1, texture);
        list.dispatch((depthProbe.width + 15) / 16, (depthProbe.height + 15) / 16, 1);
        const conduit::buffer_barrier toCopy{probeMaskBuffer, conduit::state::shader_write,
                                             conduit::state::copy_src};
        list.barrier({}, std::span(&toCopy, 1));
        list.copy_buffer(probeMaskReadback, 0, probeMaskBuffer, 0, bytes);
        return true;
    }

    void GpuTerrain::RecordVisibilityProbe(conduit::command_list& list, conduit::texture_handle ids,
                                           conduit::texture_handle depth, uint32_t pages,
                                           uint32_t pageWords) {
        if (!WantsDepthProbe() || !ids || !gpu)
            return;
        ++probeStableFrames;
        auto& dev = gpu->Dev();
        probeMaskWords = 0;
        if (RecordVisibilityMask(list, ids, pages, pageWords)) {
            probeMaskWords = pageWords;
            probeMaskPages = pages;
            probeCompute = depth && RecordDepthCells(list, depth);
            probeResultObsolete = false;
            probeSubmitted = dev.frame_number();
            return;
        }
        const uint32_t alignment = std::max(4u, gpu->Caps().limits.copy_row_pitch_alignment);
        probeRowBytes = ((depthProbe.width * 4 + alignment - 1) / alignment) * alignment;
        const uint64_t bytes = uint64_t{probeRowBytes} * depthProbe.height;
        const auto* old = probeIdReadback ? dev.get_desc(probeIdReadback) : nullptr;
        if (!old || old->size < bytes) {
            Drop(*gpu, probeIdReadback);
            conduit::buffer_desc desc;
            desc.size = bytes;
            desc.usage = conduit::buffer_usage::copy_dst;
            desc.memory = conduit::memory_class::readback;
            desc.name = "visible terrain quads";
            probeIdReadback = dev.create_buffer(desc);
        }
        if (!probeIdReadback)
            return;
        conduit::buffer_texture_copy copy;
        copy.width = depthProbe.width;
        copy.height = depthProbe.height;
        copy.buffer_row_pitch = probeRowBytes;
        gpu->Transition(list, ids, conduit::state::copy_src);
        list.copy_texture_to_buffer(probeIdReadback, ids, std::span(&copy, 1));
        probeCompute = depth && RecordDepthCells(list, depth);
        probeResultObsolete = false;
        probeSubmitted = dev.frame_number();
    }

    void GpuTerrain::RecordLate(conduit::command_list& list, conduit::texture_handle depth) {
        if (!prepared || !occluding)
            return;
        list.begin_debug_label("terrain occlusion", 0xFF4080C0u);
        const bool built = RecordHiz(list, depth, hizLevels);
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
        if (built) {
            const std::array dependencies{hiz, visibility};
            list.uav_barriers({}, dependencies);
        } else
            list.uav_barrier(visibility);
        list.set_pipeline(cullPipeline);
        list.set_bind_group(0, groups[frameSlot]);
        CullPush push{2u, bucketCount, built ? 1u : 0u, chunkRows};
        push.pad1 = compactLate ? recordCapacity : 0u;
        list.push_constants(&push, sizeof push);
        if (compactLate)
            list.dispatch_indirect(lateDispatch, 0);
        else
            list.dispatch((highWater + 63) / 64, 1, 1);
        const conduit::buffer_barrier toDraw[] = {
            {counts, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsLate, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsEarly, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsShadow, conduit::state::shader_write, conduit::state::indirect_argument},
        };
        list.barrier({}, std::span(toDraw, dx12 ? 4u : 2u));
        list.end_debug_label();
        if (skippingFaces)
            faces.RecordLate(list, built);
    }

    void GpuTerrain::CullShadows(const float planes[6][4], uint32_t slice, uint32_t slices) {
        if (!prepared || !slices)
            return;
        std::memcpy(shadowPlanes, planes, sizeof(shadowPlanes));
        shadowFirst = static_cast<uint32_t>(uint64_t{highWater} * slice / slices);
        shadowEnd = static_cast<uint32_t>(uint64_t{highWater} * (slice + 1) / slices);
        shadowSlice = slice;
        const bool limited = LimitedIndirectBudget(gpu->Caps().adapter);
        if (BucketFrustumEnabled() && slices > 1 && !meshes->UnderMemoryPressure() &&
            entries.size() <= (limited ? 4096u : 32768u))
            shadowPlan.Build(entries, highWater, bucketCount, slices);
        else
            shadowPlan.Invalidate();
        shadowPending = shadowEnd > shadowFirst;
    }

    void GpuTerrain::ShadowDraws(RenderLayer layer, std::vector<Draw>& out) const {
        out.clear();
        const int li = LayerSlot(layer);
        if (!prepared || !shadowPending || li < 0)
            return;
        const bool bucketFrustum = BucketFrustumEnabled();
        for (uint32_t b : activeBuckets[static_cast<size_t>(li)]) {
            if (bucketFrustum && !nearPlan.MayDrawInPlanes(b, shadowPlanes))
                continue;
            Draw d;
            d.page = b / static_cast<uint32_t>(kLayers.size());
            d.commandOffset = uint64_t{bucketBase[b]} * kCommandBytes;
            d.maxDraws = submission::DrawBound(bucketNeed[b], bucketCap[b]);
            d.maxDraws = shadowPlan.Limit(shadowSlice, b, shadowPlanes, d.maxDraws);
            d.countOffset = (uint64_t{bucketCount} * 2 + b) * 4;
            if (d.maxDraws)
                out.push_back(d);
        }
    }

    void GpuTerrain::Draws(RenderLayer layer, bool late, std::vector<Draw>& out) const {
        out.clear();
        const int li = LayerSlot(layer);
        if (!prepared || li < 0 || (late && !occluding))
            return;
        if (skippingFaces) {
            for (const uint32_t b : activeBuckets[static_cast<size_t>(li)])
                if (nearPlan.MayDraw(b))
                    out.push_back({b / static_cast<uint32_t>(kLayers.size()),
                                   TerrainFaces::CommandOffset(b, late), 1, 0});
            return;
        }
        const bool split = nearFirst && !late && layer == RenderLayer::Solid;
        const auto append = [&](bool nearStream) {
            for (uint32_t b : activeBuckets[static_cast<size_t>(li)]) {
                if (!nearPlan.MayDraw(b) || (split && !(nearStream ? nearPlan.Near(b) : nearPlan.Far(b))))
                    continue;
                Draw d;
                d.page = b / static_cast<uint32_t>(kLayers.size());
                d.commandOffset =
                    (uint64_t{bucketBase[b]} + (nearStream ? commandCapacity : 0u)) * kCommandBytes;
                d.maxDraws = submission::DrawBound(bucketNeed[b], bucketCap[b]);
                if (split)
                    d.maxDraws = nearPlan.CommandLimit(b, nearStream, d.maxDraws);
                d.maxDraws = nearPlan.VisibleLimit(b, d.maxDraws);
                d.countOffset = (uint64_t{nearStream ? 3u * bucketCount : late ? bucketCount : 0u} + b) * 4;
                if (d.maxDraws)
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
        const FrustumMaskBatch masks(in.frustum.planes);
        const auto visit = [&](const RecordBlock& e, uint8_t parent) {
            if (!e.size)
                return;
            const auto& head = mirror[e.start];
            if (!(head.flags & kFlagLod) && in.cullRadius > 0 &&
                !InJavaViewDistance(camX, camZ, head.chunkX, head.chunkZ, in.cullRadius))
                return;
            const uint8_t planes =
                parent ? masks.Mask(e.lo[0], e.lo[1], e.lo[2], e.hi[0], e.hi[1], e.hi[2]) : 0;
            if (planes == kFrustumOutside)
                return;
            for (const Record& r : std::span(mirror).subspan(e.start, e.size)) {
                if (in.caveCulling && r.caveSlot < bySlot.size() && r.caveBit < 32 &&
                    !(bySlot[r.caveSlot] & (1u << r.caveBit)))
                    continue;
                if (!FrustumVisibleMasked(in.frustum.planes, planes, r.minX, r.minY, r.minZ, r.maxX, r.maxY,
                                          r.maxZ))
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
        };
        if (!countCommands && entries.size() >= 1024)
            nearGrid.Visible(in.frustum.planes, visit);
        else
            for (const auto& [key, e] : entries)
                visit(e, kAllFrustumPlanes);
        return out;
    }

}
