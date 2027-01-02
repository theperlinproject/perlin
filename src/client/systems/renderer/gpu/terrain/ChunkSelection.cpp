#include "client/systems/renderer/gpu/terrain/FlatSurface.hpp"
#include "client/systems/renderer/gpu/device/IndirectPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"

#include "client/systems/renderer/gpu/terrain/TerrainDistanceSort.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainFaceSplit.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/terrain/StaticDepthGrid.hpp"
#include "client/systems/renderer/gpu/terrain/ArenaMaintenancePolicy.hpp"
#include "util/Env.hpp"
#include "world/level/chunk/ViewDistance.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace perlin::gpu {
    namespace {
        // CullRecord flags consumed by chunk_cull.slang, distinct from terrain_cull.slang.
        constexpr uint32_t kHiddenByCave = 1u;
        constexpr uint32_t kLodColumn = 2u;

        bool HiddenByCave(const ChunkMeshStore::Chunk& chunk, int sectionY) {
            return (chunk.SectionBit(sectionY) & ~chunk.secVis) != 0;
        }
    }

    uint64_t ChunkMeshStore::VertexBytes() const {
        uint64_t total = 0;
        for (const Page& p : pages)
            if (p.live)
                total += p.vb.Bytes();
        return total;
    }

    uint64_t ChunkMeshStore::PackedVertexBytes() const {
        uint64_t total = 0;
        for (const Page& p : pages)
            if (p.live && (p.vb.ElementBytes() == kHalfUvVertexBytes ||
                           p.vb.ElementBytes() == kHalfPositionVertexBytes))
                total += p.vb.Bytes();
        return total;
    }

    uint64_t ChunkMeshStore::IndexBytes() const {
        return (pattern.Buffer() ? pattern.Bytes() : 0) +
               (localPattern.Buffer() ? uint64_t{kLocalIndexCount} * sizeof(uint16_t) : 0);
    }

    bool ChunkMeshStore::KnowsCutoutTextures() const {
        if (cutoutTextureEpoch != meshEpoch) {
            cutoutTextureEpoch = meshEpoch;
            cutoutTextureBits.fill(0);
            opaqueTextureBits.fill(0);
            cutoutTexturesKnown = true;
            for (const auto* meshMap : {&chunks, &lods})
                for (const auto& entry : *meshMap) {
                    const auto& g = entry.second;
                    if ((!g.cutoutTextureFormatsKnown || g.cutoutTextures.empty()) &&
                        (g.layerCount[static_cast<size_t>(RenderLayer::Cutout)] ||
                         g.layerCount[static_cast<size_t>(RenderLayer::CutoutCull)])) {
                        cutoutTextureBits.fill(~uint64_t{0});
                        opaqueTextureBits.fill(~uint64_t{0});
                        cutoutTexturesKnown = false;
                        return false;
                    }
                    for (uint16_t id : g.cutoutTextures) {
                        cutoutTextureBits[id / 64] |= uint64_t{1} << (id % 64);
                        opaqueTextureBits[id / 64] |= uint64_t{1} << (id % 64);
                    }
                    if (g.solidTextures.empty() && g.layerCount[static_cast<size_t>(RenderLayer::Solid)])
                        opaqueTextureBits.fill(~uint64_t{0});
                    else
                        for (uint16_t id : g.solidTextures)
                            opaqueTextureBits[id / 64] |= uint64_t{1} << (id % 64);
                }
        }
        return cutoutTexturesKnown;
    }

    bool ChunkMeshStore::CutoutUsesTexture(uint16_t tile) const {
        KnowsCutoutTextures();
        return (cutoutTextureBits[tile / 64] & (uint64_t{1} << (tile % 64))) != 0;
    }

    bool ChunkMeshStore::OpaqueUsesTexture(uint16_t tile) const {
        KnowsCutoutTextures();
        return (opaqueTextureBits[tile / 64] & (uint64_t{1} << (tile % 64))) != 0;
    }

    bool ChunkMeshStore::DrawsAtlasTile(uint16_t tile) const {
        if (atlasTileEpoch != meshEpoch) {
            atlasTileEpoch = meshEpoch;
            atlasTileBits.fill(0);
            for (const auto* meshMap : {&chunks, &lods})
                for (const auto& entry : *meshMap)
                    for (uint16_t id : entry.second.atlasTiles)
                        atlasTileBits[id / 64] |= uint64_t{1} << (id % 64);
        }
        return (atlasTileBits[tile / 64] & (uint64_t{1} << (tile % 64))) != 0;
    }

    bool ChunkMeshStore::SectionReached(int sx, int sy, int sz, bool caveCulling) const {
        if (!caveCulling)
            return true;
        const auto it = chunks.find(Key(sx, sz));
        if (it == chunks.end() || it->second.secVis == ~0u)
            return true;
        return !HiddenByCave(it->second, sy);
    }

    void ChunkMeshStore::Chunk::HideSections(std::span<const int> heights) {
        const auto hides = [&](const Section& section) {
            return std::ranges::binary_search(heights, section.sy);
        };
        if (!allSections.empty()) {
            sections = std::move(allSections);
            allSections.clear();
        }
        if (std::ranges::any_of(sections, hides)) {
            allSections = sections;
            std::erase_if(sections, hides);
        }
        PrepareLayerRanges();
    }

    void ChunkMeshStore::SetHiddenSections(std::span<const glm::ivec3> cells) {
        if (cells.empty() && hiddenSections.empty())
            return;
        std::unordered_map<int64_t, std::vector<int>> next;
        for (const glm::ivec3& cell : cells)
            next[Key(cell.x, cell.z)].push_back(cell.y);
        for (auto& [key, heights] : next) {
            std::ranges::sort(heights);
            heights.erase(std::ranges::unique(heights).begin(), heights.end());
        }
        next.swap(hiddenSections);
        const auto publish = [&](int64_t key, std::span<const int> heights) {
            const auto it = chunks.find(key);
            if (it == chunks.end())
                return;
            Chunk& chunk = it->second;
            const size_t before = chunk.sections.size(), all = chunk.allSections.size();
            chunk.HideSections(heights);
            // A list that names no meshed section of this column changes nothing.
            if (!all && chunk.allSections.empty() && before == chunk.sections.size())
                return;
            chunk.surfaceRevision = ++meshEpoch;
            if (chunk.page >= 0 && chunk.page < static_cast<int>(pages.size()))
                pages[static_cast<size_t>(chunk.page)].revision = ++pageRevision;
            Note(key, false);
            ++hiddenRevision;
        };
        for (const auto& [key, heights] : next)
            if (!hiddenSections.contains(key))
                publish(key, {});
        for (const auto& [key, heights] : hiddenSections)
            if (const auto old = next.find(key); old == next.end() || old->second != heights)
                publish(key, heights);
    }

    void
    ChunkMeshStore::VisitSections(const SectionView& view, int cx, int cz, int radius,
                                  const std::function<void(const glm::ivec3&, bool, bool)>& visit) const {
        const int viewX = static_cast<int>(std::floor(view.camX / 16.0f)),
                  viewZ = static_cast<int>(std::floor(view.camZ / 16.0f));
        for (const auto& entry : chunks) {
            const Chunk& g = entry.second;
            if (g.page < 0 || (radius >= 0 &&
                               std::max(std::abs(int64_t{g.cx} - cx), std::abs(int64_t{g.cz} - cz)) > radius))
                continue;
            const bool inRange =
                view.cullRadius <= 0 || InJavaViewDistance(viewX, viewZ, g.cx, g.cz, view.cullRadius);
            const float x0 = g.cx * 16.0f, z0 = g.cz * 16.0f;
            // Both lists have the same order, so one walk tells which sections are left.
            auto left = g.sections.begin();
            for (const Section& section : g.allSections.empty() ? g.sections : g.allSections) {
                const bool hidden = left == g.sections.end() || left->sy != section.sy;
                if (!hidden)
                    ++left;
                if (std::ranges::none_of(section.count, [](uint32_t count) {
                        return count != 0;
                    }))
                    continue;
                const bool drawn =
                    !hidden && inRange && !(view.caveCulling && HiddenByCave(g, section.sy)) &&
                    FrustumSectionVisible(view.frustum.planes, kAllFrustumPlanes, x0, g.minY, g.maxY, z0,
                                          section.minY, section.maxY, x0 + 16.0f, z0 + 16.0f);
                visit({g.cx, section.sy, g.cz}, drawn, hidden);
            }
        }
    }

    void ChunkMeshStore::ClearSelections() {
        // These calls accompany a world/mesh-format reset, not an individual mesh upload. Give back
        // peak-world capacities here; ordinary queries retain them to avoid per-frame allocations.
        for (SelectionCache& selection : selections)
            selection = SelectionCache{};
        // World/format reset: no reason to retain the previous world's BFS high-water scratch.
        caveMap = CaveMap{};
        caveTraversal = CaveTraversal{};
        std::vector<SurfaceStamp>().swap(visibleSurfaces);
        std::vector<SurfaceStamp>().swap(nextVisibleSurfaces);
        ++visibleSurfaceEpoch;
    }

    void ChunkMeshStore::StampVisibleSurfaces(std::span<const Visible> visible, bool caveCulling) {
        nextVisibleSurfaces.clear();
        for (const auto& item : visible) {
            const auto& chunk = *item.chunk;
            if (chunk.layerCount[static_cast<size_t>(RenderLayer::Solid)] ||
                chunk.layerCount[static_cast<size_t>(RenderLayer::Cutout)] ||
                chunk.layerCount[static_cast<size_t>(RenderLayer::CutoutCull)])
                nextVisibleSurfaces.push_back({chunk.surfaceRevision, caveCulling ? chunk.secVis : ~0u,
                                               static_cast<uint32_t>(chunk.page), chunk.vOff});
        }
        if (nextVisibleSurfaces != visibleSurfaces) {
            visibleSurfaces.swap(nextVisibleSurfaces);
            ++visibleSurfaceEpoch;
        }
    }

    void ChunkMeshStore::Select(const Frustum& frustum, float camX, float camY, float camZ, int cullRadius,
                                bool caveCulling, double now, bool translucentOnly,
                                const StaticDepthGrid* depthGrid) {
        selected = translucentOnly ? kBlendedSections : kAllSections;
        SelectTerrain(frustum, camX, camY, camZ, cullRadius, caveCulling, now, translucentOnly, depthGrid,
                      selected);
    }

    uint64_t ChunkMeshStore::ProbeSceneEpoch(const Frustum& frustum, float camX, float camY, float camZ,
                                             int cullRadius, bool caveCulling, double now) {
        SelectTerrain(frustum, camX, camY, camZ, cullRadius, caveCulling, now, false, nullptr,
                      kProbeSourceColumns);
        return visibleSurfaceEpoch;
    }

    void ChunkMeshStore::SelectTerrain(const Frustum& frustum, float camX, float camY, float camZ,
                                       int cullRadius, bool caveCulling, double now, bool translucentOnly,
                                       const StaticDepthGrid* depthGrid, size_t cacheSlot) {
        // UpdateCave has its own time/generation gate. It must run before the cache check so a delayed
        // connectivity refresh invalidates selection even when the camera and mesh epoch are unchanged.
        if (caveCulling && !chunks.empty())
            UpdateCave(camX, camY, camZ, now);
        SelectionCache& selection = selections[cacheSlot];
        const std::array<float, 3> camera{camX, camY, camZ};
        const auto matchesView = [&](const SelectionCache& cached) {
            return cached.valid && cached.meshEpoch == meshEpoch && cached.caveEpoch == caveEpoch &&
                   cached.radius == cullRadius && cached.caveCulling == caveCulling &&
                   std::memcmp(cached.camera.data(), camera.data(), sizeof(camera)) == 0 &&
                   std::memcmp(cached.frustum.planes, frustum.planes, sizeof(frustum.planes)) == 0;
        };
        if (matchesView(selection) && selection.depthGrid == depthGrid &&
            (!depthGrid || selection.translucentEpoch == translucentRevision)) {
            selection.reused = true;
            return;
        }
        selection.valid = false;
        selection.reused = false;
        selection.distantOrder.Invalidate();
        selection.meshEpoch = meshEpoch;
        selection.caveEpoch = caveEpoch;
        selection.translucentEpoch = translucentRevision;
        selection.frustum = frustum;
        selection.camera = camera;
        selection.radius = cullRadius;
        selection.caveCulling = caveCulling;
        selection.depthGrid = depthGrid;
        for (RunCache& cache : selection.runs)
            cache.valid = false;
        ++selectionBuilds;
        auto& visible = selection.visible;
        auto& sectionMasks = selection.sectionMasks;
        sectionMasks.clear();
        if (chunks.empty() && lods.empty()) {
            visible.clear();
            selection.valid = true;
            return;
        }
        const auto& probe = selections[kProbeSourceColumns];
        if (cacheSlot == kAllSections && matchesView(probe)) {
            // The probe stops before section rejection. Preserve its unfiltered columns
            // for a later depth-grid change, including the original order of distance ties.
            visible = probe.visible;
        } else {
            SelectColumns(selection, translucentOnly);
        }
        if (cacheSlot == kProbeSourceColumns) {
            StampVisibleSurfaces(visible, caveCulling);
            selection.valid = true;
            return;
        }
        for (Visible& item : visible) {
            const Chunk& g = *item.chunk;
            const bool checkCaves = caveCulling && (g.meshSectionBits & ~g.secVis) != 0;
            if (!item.planeMask && !checkCaves && !depthGrid) {
                item.whole = true;
                continue;
            }
            const float x0 = g.cx * static_cast<float>(g.size), z0 = g.cz * static_cast<float>(g.size);
            const float extent = static_cast<float>(g.size);
            item.whole = item.selected.Build(g.sections, sectionMasks, [&](const Section& sec) {
                if (checkCaves && HiddenByCave(g, sec.sy))
                    return false;
                if (!FrustumSectionVisible(frustum.planes, item.planeMask, x0, g.minY, g.maxY, z0, sec.minY,
                                           sec.maxY, x0 + extent, z0 + extent))
                    return false;
                const auto* depth = depthGrid ? g.DepthOf(sec) : nullptr;
                return !depth || !depth->depthBounds ||
                       !depthGrid->Occludes(depth->depthMin, depth->depthMax);
            });
        }
        // Retain the established sort order for translucent ties. Drop columns with
        // no surviving sections before page ordering and the per-layer walks.
        std::erase_if(visible, [](const Visible& item) {
            return !item.whole && item.selected.Empty();
        });
        selection.valid = true;
    }

    void ChunkMeshStore::SelectColumns(SelectionCache& selection, bool translucentOnly) {
        ++columnBuilds;
        auto& visible = selection.visible;
        visible.clear();
        const auto& frustum = selection.frustum;
        const float camX = selection.camera[0], camZ = selection.camera[2];
        const int cullRadius = selection.radius;
        const auto hasBlend = [](const Chunk& g) {
            return g.layerCount[static_cast<size_t>(RenderLayer::Translucent)] ||
                   g.layerCount[static_cast<size_t>(RenderLayer::TranslucentCull)];
        };
        const int cullCx = static_cast<int>(std::floor(camX / 16.0f)),
                  cullCz = static_cast<int>(std::floor(camZ / 16.0f));
        const FrustumMaskBatch masks(frustum.planes);
        // PackTerrainFrustum zeros every plane when a shader pack disables culling.
        constexpr float disabledPlanes[6][4]{};
        const bool disabled = std::memcmp(frustum.planes, disabledPlanes, sizeof(disabledPlanes)) == 0;
        const auto& columns = translucentOnly ? blended : candidates;
        constexpr size_t kEnoughForRegions = 1024;
        const bool useRegions = cullRadius > 0 && !disabled && columns.size() >= kEnoughForRegions;
        if (useRegions)
            regions.Build(masks, cullCx, cullCz, cullRadius, lowestY, highestY);
        for (const Candidate& c : columns) {
            const auto region = useRegions ? regions.Of(c.cx, c.cz) : RegionMasks::Kind::Test;
            if (region == RegionMasks::Kind::Outside)
                continue;
            const float x0 = c.cx * 16.0f, z0 = c.cz * 16.0f;
            uint8_t mask = 0;
            if (region == RegionMasks::Kind::Test) {
                if (cullRadius > 0 && !InJavaViewDistance(cullCx, cullCz, c.cx, c.cz, cullRadius))
                    continue;
                if (!disabled)
                    mask = masks.Mask(x0, c.minY, z0, x0 + 16.0f, c.maxY, z0 + 16.0f);
                if (mask == kFrustumOutside)
                    continue;
            }
            const Chunk& g = *c.chunk;
            if (g.page < 0 || g.sections.empty())
                continue;
            const float dx = x0 + 8.0f - camX, dz = z0 + 8.0f - camZ;
            visible.push_back({&g, dx * dx + dz * dz, mask && g.size != 16 ? kAllFrustumPlanes : mask});
        }

        SortTerrainDistances(visible, selection.sortScratch);
        const size_t realCount = visible.size();
        for (const auto& [gkey, group] : lodGroups) {
            const auto groupResult =
                frustum.Test(group.x0, group.minY, group.z0, group.x1, group.maxY, group.z1);
            if (groupResult == Frustum::Result::Outside)
                continue;
            for (const Chunk* g : group.members) {
                if (g->page < 0 || g->sections.empty() || (translucentOnly && !hasBlend(*g)))
                    continue;
                const float s = static_cast<float>(g->size);
                const float x0 = g->cx * s, z0 = g->cz * s;
                uint8_t mask = 0;
                if (groupResult != Frustum::Result::Inside) {
                    mask = masks.Mask(x0, g->minY, z0, x0 + s, g->maxY, z0 + s);
                    if (mask == kFrustumOutside)
                        continue;
                }
                const float dx = x0 + s * 0.5f - camX, dz = z0 + s * 0.5f - camZ;
                visible.push_back({g, dx * dx + dz * dz, mask});
            }
        }
        std::sort(visible.begin() + static_cast<std::ptrdiff_t>(realCount), visible.end(),
                  [](const Visible& x, const Visible& y) {
                      if (x.chunk->page != y.chunk->page)
                          return x.chunk->page < y.chunk->page;
                      return x.chunk->iOff[0] < y.chunk->iOff[0];
                  });
    }

    void ChunkMeshStore::BuildCullRecords(RenderLayer layer, std::vector<CullRecord>& records,
                                          std::vector<CullBucket>& buckets, bool caveCulling, bool append,
                                          std::span<const CullColumn<Chunk>> ordered) const {
        if (!append)
            records.clear();
        buckets.clear();
        const size_t slot = static_cast<size_t>(layer);
        const auto add = [&](const Chunk& g, bool lod) {
            if (g.page < 0 || !g.layerCount[slot])
                return;
            const float s = static_cast<float>(g.size);
            const float x0 = g.cx * s, z0 = g.cz * s;
            for (const Section& sec : g.sections) {
                if (!sec.count[slot])
                    continue;
                CullRecord r{};
                r.minX = x0;
                r.minY = sec.minY;
                r.minZ = z0;
                r.maxX = x0 + s;
                r.maxY = sec.maxY;
                r.maxZ = z0 + s;
                r.first = g.iOff[slot] + sec.start[slot];
                r.count = sec.count[slot];
                r.chunkX = g.cx;
                r.chunkZ = g.cz;
                if (caveCulling && !lod && g.secVis != ~0u && HiddenByCave(g, sec.sy))
                    r.flags |= kHiddenByCave;
                if (lod)
                    r.flags |= kLodColumn;
                records.push_back(r);
            }
        };
        static thread_local std::vector<CullColumn<Chunk>> scratch;
        if (ordered.empty()) {
            OrderCullColumns(chunks, lods, scratch);
            ordered = scratch;
        }
        for (const auto& column : ordered) {
            const auto& g = *column.chunk;
            if (!g.layerCount[slot])
                continue;
            const size_t first = records.size();
            add(g, column.lod);
            if (records.size() == first)
                continue;
            if (!g.contiguous[slot])
                std::sort(records.begin() + static_cast<std::ptrdiff_t>(first), records.end(),
                          [](const CullRecord& a, const CullRecord& b) {
                              return a.first < b.first;
                          });
            if (buckets.empty() || buckets.back().page != column.page)
                buckets.push_back({column.page, static_cast<uint32_t>(first), 0});
            buckets.back().count += static_cast<uint32_t>(records.size() - first);
        }
    }

    void ChunkMeshStore::CollectRuns(RenderLayer layer, bool farToNear, std::vector<Run>& out,
                                     const float* faceCamera) {
        const auto view = CollectRunsView(layer, farToNear, out, faceCamera);
        if (view.empty())
            out.clear();
        else if (view.data() != out.data() || view.size() != out.size())
            out.assign(view.begin(), view.end());
    }

    std::span<const ChunkMeshStore::Run> ChunkMeshStore::CollectRunsView(RenderLayer layer, bool farToNear,
                                                                         std::vector<Run>& scratch,
                                                                         const float* faceCamera) {
        SelectionCache& selection = selections[selected];
        // An upload/unload can invalidate the stored pointers. The normal frame calls Select first;
        // also make a caller that skipped it safe rather than dereferencing old section storage.
        if (!selection.valid || selection.meshEpoch != meshEpoch || selection.caveEpoch != caveEpoch) {
            scratch.clear();
            return scratch;
        }
        // A moving camera or incoming mesh stream normally changes selection every frame. Keep that
        // path's single output write; admit a run cache only after this selection is reused.
        if (!selection.reused) {
            BuildRuns(selection, layer, farToNear, scratch, faceCamera);
            runBuilds++;
            return scratch;
        }
        RunCache& cache = selection.runs[static_cast<size_t>(layer)];
        const bool faceCull = faceCamera != nullptr;
        if (!cache.valid || cache.farToNear != farToNear || cache.faceCull != faceCull ||
            (faceCull && std::memcmp(cache.camera.data(), faceCamera, sizeof(cache.camera)) != 0)) {
            BuildRuns(selection, layer, farToNear, cache.runs, faceCamera);
            cache.farToNear = farToNear;
            cache.faceCull = faceCull;
            if (faceCull)
                std::copy_n(faceCamera, 3, cache.camera.data());
            cache.valid = true;
            cache.revision = ++runBuilds;
        }
        return cache.runs;
    }

    uint64_t ChunkMeshStore::RunRevision(RenderLayer layer, std::span<const Run> runs) const {
        const auto& cached = selections[selected].runs[static_cast<size_t>(layer)];
        return cached.valid && cached.runs.data() == runs.data() && cached.runs.size() == runs.size()
                   ? cached.revision
                   : 0;
    }

    ChunkMeshStore::GatheredTerrain
    ChunkMeshStore::GatherDirectTerrain(RenderLayer layer, std::span<const Run> runs, uint32_t indexBudget) {
        const auto* depthGrid = selections[selected].depthGrid;
        const size_t maxCachedRuns = depthGrid && !depthGrid->visibleQuads.empty() ? 128 * 1024 : 32 * 1024;
        constexpr unsigned stableFrameCount = 8;
        if (trimFrames || memoryPressure || !selections[selected].reused || runs.size() < 3 ||
            runs.size() > maxCachedRuns)
            return {};

        auto& cache = gatheredLayers[static_cast<size_t>(layer)];
        // A reused selection already identifies the exact, ordered ranges.
        // Other callers can still reuse a buffer by matching all its ranges.
        const uint64_t revision = RunRevision(layer, runs);
        const bool sameRuns = revision && revision == cache.runRevision;
        cache.runRevision = revision;
        if (cache.meshEpoch != meshEpoch || (!sameRuns && !std::ranges::equal(cache.runs, runs))) {
            if (cache.indices && !cache.retireFrames)
                cache.retireFrames = std::max(8u, gpu->Frames() + 2u);
            cache.meshEpoch = meshEpoch;
            cache.runs.assign(runs.begin(), runs.end());
            cache.batches.clear();
            cache.stableFrames = 1;
            cache.attempted = false;
            return {};
        }
        if (cache.stableFrames < stableFrameCount)
            ++cache.stableFrames;
        if (cache.retireFrames || cache.stableFrames < stableFrameCount)
            return {};
        if (cache.indices)
            return {cache.indices, cache.batches};
        if (cache.attempted)
            return {};
        cache.attempted = true;

        const uint32_t count = PlanGatheredTerrain(runs, PatternIndices(), indexBudget, cache.batches);
        if (!count)
            return {};
        auto& device = gpu->Dev();
        conduit::buffer_desc desc;
        desc.size = uint64_t{count} * sizeof(uint32_t);
        desc.usage = conduit::buffer_usage::index;
        desc.memory = conduit::memory_class::gpu_mappable;
        desc.name = "visible terrain indices";
        if (desc.size > gpu->Caps().limits.max_buffer_size)
            return {};
        const auto indices = device.create_buffer(desc);
        if (!indices)
            return {};
        auto* data = device.map(indices);
        if (!data) {
            device.destroy(indices);
            return {};
        }
        for (const auto& batch : cache.batches)
            GatherQuadIndices(data + size_t{batch.firstIndex} * sizeof(uint32_t),
                              runs.subspan(batch.firstRun, batch.runCount));
        device.flush(indices, 0, desc.size);
        cache.indices = indices;
        return {cache.indices, cache.batches};
    }

    ChunkMeshStore::GatheredBlend
    ChunkMeshStore::GatherBlendedTerrain(RenderLayer layer, std::span<const Run> runs, uint64_t byteBudget) {
        if (trimFrames || memoryPressure || extBytes || !selections[selected].reused || runs.size() < 8)
            return {};
        const bool metal = gpu->Api() == conduit::api::metal;
        const bool native = gpu->Api() == conduit::api::vulkan || gpu->Api() == conduit::api::d3d12;
        const bool limited = LimitedIndirectBudget(gpu->Caps().adapter);
        const BlendSavings savings = !native ? BlendSavings{}
                                             : limited ? BlendSavings{24, 16u << 10}
                                                       : BlendSavings{8, 128u << 10};
        if (runs.size() < (native ? savings.minSpans : 128u))
            return {};
        if (native && limited)
            byteBudget = std::min<uint64_t>(byteBudget, 2u << 20);
        if (metal ? runs.size() > 128 * 1024 : pages.size() < 2 || runs.size() > 8192)
            return {};
        auto& cache = blendCaches[layer == RenderLayer::TranslucentCull ? 1 : 0];
        const uint64_t revision = RunRevision(layer, runs);
        const bool sameRuns = revision && revision == cache.runRevision;
        cache.runRevision = revision;
        if (cache.meshEpoch != meshEpoch || cache.sortEpoch != translucentRevision ||
            (!sameRuns && !std::ranges::equal(cache.runs, runs))) {
            if (cache.buffer && !cache.retireFrames)
                cache.retireFrames = std::max(8u, gpu->Frames() + 2u);
            cache.meshEpoch = meshEpoch;
            cache.sortEpoch = translucentRevision;
            cache.runs.assign(runs.begin(), runs.end());
            cache.copies.clear();
            cache.batches.clear();
            cache.stableFrames = 0;
            cache.uploaded = 0;
            cache.attempted = false;
            return {};
        }
        // Decide before the direct index cache would allocate for the same layer.
        const uint32_t warmup = metal ? 8u : !native ? 7u : limited ? 12u : 5u;
        if (cache.stableFrames < warmup)
            ++cache.stableFrames;
        if (cache.retireFrames || cache.stableFrames < warmup)
            return {};
        if (cache.buffer) {
            if (cache.uploaded == cache.copies.size())
                return {cache.buffer, cache.batches};
            return {{}, {}, true};
        }
        if (cache.attempted)
            return {};
        cache.attempted = true;
        const auto strideFor = [&](uint32_t page) {
            return page < pages.size() && Vertices(page) ? VertexStride(page) : 0u;
        };
        const uint64_t bytes =
            PlanBlendedTerrain(runs, PatternIndices(), byteBudget, !metal, strideFor, cache.batches, savings);
        if (!bytes || bytes > gpu->Caps().limits.max_buffer_size)
            return {};
        auto& device = gpu->Dev();
        const auto reported = device.query_memory_budget();
        if (reported.valid &&
            (reported.device_usage > UINT64_MAX - bytes ||
             TerrainMemoryPressure(false, true, reported.device_budget, reported.device_usage + bytes)))
            return {};
        uint64_t offset = 0;
        cache.copies.reserve(runs.size());
        for (const Run& run : runs) {
            const auto& vb = pages[run.page].vb;
            const uint64_t from = uint64_t{LocalVertexBase(run.first)} * vb.ElementBytes();
            const uint64_t size = uint64_t{LocalVertexBase(run.count)} * vb.ElementBytes();
            if (from + size > vb.Bytes() || (!metal && size > BlendCache::kCopyBytesPerFrame)) {
                cache.copies.clear();
                return {};
            }
            cache.copies.push_back({vb.Buffer(), from, offset, size});
            offset += size;
        }
        conduit::buffer_desc desc;
        desc.size = bytes;
        desc.memory = conduit::memory_class::gpu_only;
        desc.usage = conduit::buffer_usage::copy_dst | conduit::buffer_usage::vertex;
        desc.name = "ordered visible blend vertices";
        cache.buffer = device.create_buffer(desc);
        return {{}, {}, static_cast<bool>(cache.buffer)};
    }

    void ChunkMeshStore::BuildRuns(SelectionCache& selection, RenderLayer layer, bool farToNear,
                                   std::vector<Run>& out, const float* faceCamera) const {
        out.clear();
        const auto& visible = selection.visible;
        const auto& sectionMasks = selection.sectionMasks;
        const size_t slot = static_cast<size_t>(layer);
        const size_t boundsSlot =
            static_cast<size_t>(std::ranges::find(kBoundedLayers, layer) - kBoundedLayers.begin());
        const bool rasterCoverage = selection.depthGrid && !selection.depthGrid->visibleQuads.empty() &&
                                    (layer == RenderLayer::Solid || (selection.depthGrid->includesCutout &&
                                                                     boundsSlot < kBoundedLayers.size()));
        const int split = SplitSlot(layer);
        const auto push = [&](uint32_t page, uint32_t start, uint32_t count) {
            if (!out.empty() && out.back().page == page && out.back().first + out.back().count == start)
                out.back().count += count;
            else
                out.push_back({page, start, count});
        };
        const auto emit = [&](const Visible& item) {
            const Chunk& g = *item.chunk;
            if (!g.layerCount[slot])
                return;
            const StaticDepthGrid* depthGrid =
                boundsSlot < kBoundedLayers.size() && !g.boundedRuns.empty() ? selection.depthGrid : nullptr;
            const auto* blendBounds = farToNear && selection.depthGrid &&
                                              !selection.depthGrid->depths.empty() && g.sort &&
                                              g.sort->boundsOrderReliable && !g.sort->quadBounds.empty()
                                          ? g.sort.get()
                                          : nullptr;
            const bool skipBack = faceCamera && farToNear && layer == RenderLayer::TranslucentCull &&
                                  g.sort && g.sort->flatSurface &&
                                  SkipUnderside(item.distance, faceCamera[1], g.sort->surfaceY);
            if (!skipBack && item.whole && !depthGrid && !rasterCoverage && !blendBounds && (!faceCamera || split < 0) &&
                g.contiguous[slot]) {
                push(static_cast<uint32_t>(g.page), g.iOff[slot], g.layerCount[slot]);
                return;
            }
            constexpr float margin = 0.5f;
            const float s = static_cast<float>(g.size);
            const float x0 = static_cast<float>(g.cx) * s, z0 = static_cast<float>(g.cz) * s;
            uint32_t columnMask = 1u << 3;
            if (faceCamera && split >= 0) {
                columnMask |= (faceCamera[0] > x0 - margin ? 1u << 0 : 0u);
                columnMask |= (faceCamera[2] > z0 - margin ? 1u << 2 : 0u);
                columnMask |= (faceCamera[2] < z0 + s + margin ? 1u << 4 : 0u);
                columnMask |= (faceCamera[0] < x0 + s + margin ? 1u << 6 : 0u);
            }
            std::span<const uint16_t> tiles;
            if (rasterCoverage && layer != RenderLayer::Solid &&
                std::ranges::any_of(g.cutoutTextures, [&](uint16_t tile) {
                    return selection.depthGrid->ChangingTexture(tile);
                }))
                tiles = g.cutoutQuadTextures[layer == RenderLayer::Cutout ? 0 : 1];
            const auto emitSection = [&](const Section& sec) {
                if (!sec.count[slot])
                    return;
                const uint32_t first = g.iOff[slot] + sec.start[slot];
                const auto* depth = depthGrid && !rasterCoverage ? g.DepthOf(sec) : nullptr;
                const auto pushVisible = [&](uint32_t start, uint32_t count) {
                    if (blendBounds) {
                        const uint32_t layerStart =
                            layer == RenderLayer::TranslucentCull ? blendBounds->layerQuads[0] : 0;
                        if (layerStart + (uint64_t{start} + count - g.iOff[slot]) / kIndicesPerQuad >
                            blendBounds->order.size()) {
                            push(static_cast<uint32_t>(g.page), start, count);
                            return;
                        }
                        for (uint32_t offset = start; offset < start + count; offset += kIndicesPerQuad) {
                            const uint32_t current = layerStart + (offset - g.iOff[slot]) / kIndicesPerQuad;
                            const auto& bounds = blendBounds->quadBounds[blendBounds->order[current]];
                            if (!selection.depthGrid->Occludes(bounds.lo, bounds.hi))
                                push(static_cast<uint32_t>(g.page), offset, kIndicesPerQuad);
                        }
                        return;
                    }
                    if (rasterCoverage) {
                        const uint32_t page = static_cast<uint32_t>(g.page);
                        selection.depthGrid->VisibleRuns(
                            page, start / kIndicesPerQuad, (start + count) / kIndicesPerQuad,
                            g.iOff[slot] / kIndicesPerQuad, tiles, [&](uint32_t firstQuad, uint32_t quads) {
                                push(page, firstQuad * kIndicesPerQuad, quads * kIndicesPerQuad);
                            });
                        return;
                    }
                    if (!depth || !depth->boundsCount[boundsSlot]) {
                        push(static_cast<uint32_t>(g.page), start, count);
                        return;
                    }
                    const auto ranges =
                        std::span(g.boundedRuns)
                            .subspan(depth->boundsFirst[boundsSlot], depth->boundsCount[boundsSlot]);
                    for (const BoundedTerrainRun& range : ranges) {
                        const uint32_t rangeFirst = g.iOff[slot] + range.first;
                        const uint32_t begin = std::max(start, rangeFirst);
                        const uint32_t end = std::min(start + count, rangeFirst + range.count);
                        if (end <= begin)
                            continue;
                        const glm::vec3 lo{range.lo[0], range.lo[1], range.lo[2]};
                        const glm::vec3 hi{range.hi[0], range.hi[1], range.hi[2]};
                        if (!depthGrid->Occludes(lo - glm::vec3(0.01f), hi + glm::vec3(0.01f)))
                            push(static_cast<uint32_t>(g.page), begin, end - begin);
                    }
                };
                if (faceCamera && HasCompleteFaceSplit(sec, layer)) {
                    const auto& faces = sec.faces[static_cast<size_t>(split)];
                    // Face groups: 0 +x, 1 +y, 2 +z, 3 any, 4 -z, 5 -y, 6 -x, by the side the camera must be on.
                    uint32_t mask = columnMask;
                    if (faceCamera[1] > sec.minY - margin)
                        mask |= 1u << 1;
                    if (faceCamera[1] < sec.maxY + margin)
                        mask |= 1u << 5;
                    uint32_t offset = first;
                    for (int k = 0; k < kFaceGroups; k++) {
                        const uint32_t n = faces[static_cast<size_t>(k)];
                        if (n && (mask & (1u << k)))
                            pushVisible(offset, n);
                        offset += n;
                    }
                    return;
                }
                pushVisible(first, skipBack ? sec.count[slot] / 2 : sec.count[slot]);
            };
            if (item.whole) {
                for (const auto& section : g.sections)
                    emitSection(section);
            } else {
                item.selected.ForEach(g.sections, sectionMasks, emitSection);
            }
        };
        if (farToNear) {
            for (auto it = visible.rbegin(); it != visible.rend(); ++it)
                emit(*it);
            return;
        }
        constexpr float kNearSq = 40.0f * 40.0f;
        size_t i = 0;
        for (; i < visible.size() && visible[i].distance <= kNearSq; i++)
            emit(visible[i]);
        const size_t nearRuns = out.size();
        const auto distant = std::span<const Visible>(visible).subspan(i);
        if (distant.empty())
            return;
        // For opaque layers, section ranges are already increasing within
        // each allocation. Share the sorted distant-column order across layers.
        if (distant.size() > 1) {
            auto& order = selection.distantOrder;
            if (lods.empty())
                order.BuildIndexed(distant, std::span<const Candidate>(candidates), meshEpoch);
            else
                order.Build(distant);
            const int page = nearRuns ? static_cast<int>(out.back().page) : -1;
            const uint64_t tail = nearRuns ? uint64_t{out.back().first} + out.back().count : 0;
            if (order.CanStream(distant, page, tail)) {
                for (size_t n : order.Indices())
                    emit(distant[n]);
                return;
            }
        }
        for (; i < visible.size(); i++)
            emit(visible[i]);
        if (out.size() - nearRuns < 2)
            return;
        std::sort(out.begin() + static_cast<std::ptrdiff_t>(nearRuns), out.end(),
                  [](const Run& a, const Run& b) {
                      return a.page != b.page ? a.page < b.page : a.first < b.first;
                  });
        size_t w = nearRuns;
        for (size_t r = nearRuns; r < out.size(); r++) {
            if (w > nearRuns && out[w - 1].page == out[r].page &&
                out[w - 1].first + out[w - 1].count == out[r].first)
                out[w - 1].count += out[r].count;
            else
                out[w++] = out[r];
        }
        out.resize(w);
    }

    void ChunkMeshStore::MapCaveColumns() {
        CaveMap& map = caveMap;
        map.generation = generation;
        map.columns.clear();
        map.columns.reserve(chunks.size());
        int minX = INT_MAX, maxX = INT_MIN, minZ = INT_MAX, maxZ = INT_MIN;
        map.minSection = INT_MAX;
        map.maxSection = INT_MIN;
        for (auto& [key, chunk] : chunks) {
            map.columns.push_back(&chunk);
            minX = std::min(minX, chunk.cx);
            maxX = std::max(maxX, chunk.cx);
            minZ = std::min(minZ, chunk.cz);
            maxZ = std::max(maxZ, chunk.cz);
            if (!chunk.conn.count)
                continue; // nothing is known about it, so every view goes through
            map.minSection = std::min(map.minSection, chunk.visMin);
            map.maxSection = std::max(map.maxSection, chunk.visMin + static_cast<int>(chunk.conn.count) - 1);
        }
        map.minX = minX;
        map.minZ = minZ;
        map.width = maxX - minX + 1;
        map.depth = maxZ - minZ + 1;
        map.grid.assign(static_cast<size_t>(map.width) * map.depth, nullptr);
        for (const Chunk* chunk : map.columns)
            map.grid[static_cast<size_t>(chunk->cz - minZ) * map.width + (chunk->cx - minX)] = chunk;
    }

    void ChunkMeshStore::UpdateCave(float camX, float camY, float camZ, double frameSeconds) {
        if (chunks.empty())
            return;
        const int cameraChunkX = static_cast<int>(std::floor(camX / 16.0f)),
                  cameraChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        const int cameraSectionY = static_cast<int>(std::floor(camY / 16.0f));
        const bool changedSection =
            caveCam[0] != cameraChunkX || caveCam[1] != cameraSectionY || caveCam[2] != cameraChunkZ;
        if (!changedSection) {
            if (caveGeneration == generation)
                return;
            constexpr double refreshIntervalSeconds = 0.15;
            if (frameSeconds - caveLastRun < refreshIntervalSeconds)
                return;
        }
        caveLastRun = frameSeconds;
        caveEpoch++;
        caveGeneration = generation;
        caveCam[0] = cameraChunkX;
        caveCam[1] = cameraSectionY;
        caveCam[2] = cameraChunkZ;

        if (caveMap.generation != generation)
            MapCaveColumns();
        const CaveMap& map = caveMap;
        const auto showAll = [&] {
            for (Chunk* chunk : map.columns)
                chunk->secVis = ~0u;
        };
        const int column = cameraChunkX - map.minX, row = cameraChunkZ - map.minZ;
        if (map.minSection > map.maxSection || column < 0 || column >= map.width || row < 0 ||
            row >= map.depth)
            return showAll();
        // Only air lies above and below the columns. One section of it there sees as much as the eye far
        // away does, so that a high flight still hides the caves.
        const int section = std::clamp(cameraSectionY, map.minSection - 1, map.maxSection + 1);
        const int minSection = std::min(map.minSection, section),
                  maxSection = std::max(map.maxSection, section);
        const int height = maxSection - minSection + 1;
        if (height > 32)
            return showAll();

        const auto reached = caveTraversal.Walk(
            map.width, map.depth, height, column, row, section - minSection, [&](size_t at) {
                const Chunk* chunk = map.grid[at];
                return chunk && chunk->conn.count
                           ? CaveColumnView{&chunk->conn, static_cast<unsigned>(chunk->visMin - minSection)}
                           : CaveColumnView{};
            });
        for (Chunk* chunk : map.columns) {
            if (!chunk->conn.count) {
                chunk->secVis = ~0u;
                continue;
            }
            const uint32_t columnMask =
                reached[static_cast<size_t>(chunk->cz - map.minZ) * map.width + (chunk->cx - map.minX)];
            const int shift = chunk->visMin - minSection;
            chunk->secVis = shift >= 0 ? (columnMask >> shift) : (columnMask << -shift);
        }
    }
}
