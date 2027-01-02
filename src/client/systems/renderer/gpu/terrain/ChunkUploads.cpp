#include "client/systems/renderer/gpu/terrain/FlatSurface.hpp"
#include "client/systems/renderer/gpu/terrain/SectionUpload.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "util/Env.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainGather.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainFaceSplit.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/terrain/ArenaEvacuation.hpp"
#include "client/systems/renderer/gpu/terrain/ArenaMaintenancePolicy.hpp"
#include "client/systems/gfx/QuadIndices.hpp"

#include <algorithm>
#include <numeric>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace perlin::gpu {
    bool ChunkMeshStore::Upload(MeshMap& target, bool lod, int cx, int cz, int size, const Tessellator& tess,
                                uint64_t version) {
        const int64_t key = Key(cx, cz);
        const auto& verts = tess.Vertices();
        auto it = target.find(key);
        if (verts.empty() || tess.Empty()) {
            if (it != target.end()) {
                meshEpoch++;
                Note(key, lod);
                EraseMesh(target, it, lod);
                if (!lod)
                    generation++;
            }
            return true;
        }
        if (it != target.end() && it->second.version == version)
            return true;

        Chunk g;
        uint32_t quads = 0;
        for (size_t l = 0; l < kRenderLayerCount; l++) {
            g.layerCount[l] = static_cast<uint32_t>(tess.Indices(static_cast<RenderLayer>(l)).size() / 6 * 6);
            quads += g.layerCount[l] / 6;
        }
        if (!quads) {
            Remove(lod, cx, cz);
            return true;
        }
        g.vCount = quads * 4;
        const auto layout = halfUvPacking && vertexStride == kCompactVertexBytes && !extBytes
                                ? PreparedHalfTerrainLayout(tess, halfPositionPacking)
                                : HalfTerrainLayout{};
        bool half = layout.uv;
        bool halfPosition = layout.position;
        bool reuse = false;
        uint32_t stride;
        for (;;) {
            stride = halfPosition ? kHalfPositionVertexBytes : half ? kHalfUvVertexBytes : vertexStride;
            // Staging is ordered before the new draws and after previous frames. A
            // replacement that fits can keep its existing range without peak VRAM growth.
            if (it != target.end()) {
                const Chunk& previous = it->second;
                const Page& page = pages[static_cast<size_t>(previous.page)];
                if (g.vCount <= previous.vCount && page.vb.ElementBytes() == stride && page.vb.Buffer() &&
                    (!extBytes || page.ext.Buffer())) {
                    g.page = previous.page;
                    g.vOff = previous.vOff;
                    reuse = true;
                    break;
                }
            }
            if (Alloc(g.vCount, g, stride))
                break;
            // Fall back to the next exact layout if this pool cannot grow.
            if (halfPosition) {
                halfPosition = false;
            } else if (half) {
                half = false;
            } else
                return false;
        }
        Page& pg = pages[static_cast<size_t>(g.page)];
        if (!pg.vb.Buffer() || (extBytes && !pg.ext.Buffer()) || !EnsurePattern((g.vOff + g.vCount) / 4)) {
            if (!reuse)
                Free(g);
            return false;
        }
        {
            uint32_t q = g.vOff / 4;
            for (size_t l = 0; l < kRenderLayerCount; l++) {
                g.iOff[l] = q * 6;
                q += g.layerCount[l] / 6;
            }
        }

        const uint32_t vertexLimit = static_cast<uint32_t>(verts.size());
        const auto layerIndices = [&](size_t l) {
            return std::span<const uint32_t>(tess.Indices(static_cast<RenderLayer>(l)))
                .first(g.layerCount[l]);
        };
        const bool cacheTerrainData = gpu && gpu->Api() == conduit::api::metal && !lod && !extBytes;
        if (cacheTerrainData) {
            std::array<uint64_t, 1024> seen{};
            size_t slot = 0;
            for (const RenderLayer layer : {RenderLayer::Cutout, RenderLayer::CutoutCull}) {
                const auto indices = layerIndices(static_cast<size_t>(layer));
                auto& tiles = g.cutoutQuadTextures[slot++];
                tiles.reserve(indices.size() / kIndicesPerQuad);
                for (size_t first = 0; first + kIndicesPerQuad <= indices.size(); first += kIndicesPerQuad) {
                    const auto corners = QuadSources(indices.data() + first, vertexLimit);
                    const auto tile = static_cast<uint16_t>(verts[corners[0]].light >> 16);
                    tiles.push_back(tile);
                    for (uint32_t vertex : corners)
                        g.cutoutTextureFormatsKnown &= (verts[vertex].light >> 16) == tile;
                    const uint64_t mask = uint64_t{1} << (tile % 64);
                    if (!(seen[tile / 64] & mask)) {
                        seen[tile / 64] |= mask;
                        g.cutoutTextures.push_back(tile);
                    }
                }
            }
        }
        if (cacheTerrainData) {
            std::array<uint64_t, 1024> seen{};
            const auto indices = layerIndices(static_cast<size_t>(RenderLayer::Solid));
            for (size_t first = 0; first + kIndicesPerQuad <= indices.size(); first += kIndicesPerQuad)
                for (uint32_t corner : QuadSources(indices.data() + first, vertexLimit)) {
                    const auto tile = static_cast<uint16_t>(verts[corner].light >> 16);
                    const uint64_t bit = uint64_t{1} << (tile % 64);
                    if (!(seen[tile / 64] & bit)) {
                        seen[tile / 64] |= bit;
                        g.solidTextures.push_back(tile);
                    }
                }
        }

        static constexpr size_t kSortLayers[2] = {static_cast<size_t>(RenderLayer::Translucent),
                                                  static_cast<size_t>(RenderLayer::TranslucentCull)};
        std::shared_ptr<SortCache> sortCache;
        // LODs do not retain a sort cache. With no camera yet, gather
        // their original order directly into staging.
        if ((!lod || sortKnown) && (g.layerCount[kSortLayers[0]] || g.layerCount[kSortLayers[1]])) {
            sortCache = std::make_shared<SortCache>();
            sortCache->stride = stride;
            const auto& secs = tess.Sections();
            uint32_t cacheQuad = 0;
            for (int s = 0; s < 2; s++) {
                const size_t l = kSortLayers[s];
                const uint32_t layerQuads = g.layerCount[l] / 6;
                sortCache->layerQuads[s] = layerQuads;
                sortCache->firstVertex[s] = g.iOff[l] / 6 * 4;
                if (!layerQuads)
                    continue;
                if (secs.empty()) {
                    sortCache->ranges.push_back({cacheQuad, layerQuads});
                } else {
                    for (const MeshSection& ms : secs) {
                        const uint32_t first = std::min(ms.start[l] / 6, layerQuads);
                        const uint32_t n = std::min(ms.count[l] / 6, layerQuads - first);
                        if (n)
                            sortCache->ranges.push_back({cacheQuad + first, n});
                    }
                }
                cacheQuad += layerQuads;
            }
        }

        // Gather each layer directly from its source indices. Translucent
        // vertices are gathered into their persistent sort cache only once;
        // staging copies that cache even when no initial sort is necessary.
        const auto copyOrdered = [&](uint8_t* out, const uint8_t* ordered, size_t layer, size_t bytesPer) {
            std::memcpy(out, ordered + size_t{g.iOff[layer] / 6 * 4 - g.vOff} * bytesPer,
                        size_t{g.layerCount[layer] / 6 * 4} * bytesPer);
        };
        const bool verticesOrdered = !half && tess.orderedStride == stride &&
                                     tess.orderedVertices.size() == size_t{g.vCount} * stride;
        const auto gather = [&](uint8_t* out, size_t layer) {
            if (verticesOrdered)
                return copyOrdered(out, tess.orderedVertices.data(), layer, stride);
            GatherTerrainVertices(out, verts, layerIndices(layer), stride, half, halfPosition);
        };
        std::span<const uint8_t> extra;
        bool extraOrdered = false;
        if (extBytes && extConvert && pg.ext.Buffer()) {
            static thread_local std::vector<uint8_t> fallback;
            extra = extConvert(tess, fallback);
            extraOrdered = extra.data() == tess.packVertices.data();
            if (extra.size() != size_t{extraOrdered ? g.vCount : vertexLimit} * extBytes)
                extra = {};
        }
        const auto gatherExt = [&](uint8_t* out, size_t layer) {
            if (extraOrdered)
                return copyOrdered(out, extra.data(), layer, extBytes);
            GatherTerrainBytes(out, extra.data(), vertexLimit, layerIndices(layer), extBytes, extBytes);
        };
        std::array<QuadUploadRanges, 2> initialChanges{};
        if (sortCache) {
            SortCache& sc = *sortCache;
            const uint32_t cacheVerts = (sc.layerQuads[0] + sc.layerQuads[1]) * 4;
            // The gather below overwrites every vertex before staging.
            sc.vertices = std::make_unique_for_overwrite<uint8_t[]>(size_t{cacheVerts} * stride);
            if (!extra.empty())
                sc.ext = std::make_unique_for_overwrite<uint8_t[]>(size_t{cacheVerts} * extBytes);
            uint32_t at = 0;
            for (int s = 0; s < 2; s++) {
                const uint32_t n = sc.layerQuads[s] * 4;
                if (!n)
                    continue;
                gather(sc.vertices.get() + static_cast<size_t>(at) * stride, kSortLayers[s]);
                if (sc.ext)
                    gatherExt(sc.ext.get() + static_cast<size_t>(at) * extBytes, kSortLayers[s]);
                at += n;
            }
            sc.order.resize(cacheVerts / 4);
            std::iota(sc.order.begin(), sc.order.end(), 0u);
            sc.centers = std::make_unique_for_overwrite<float[]>(size_t{cacheVerts / 4} * 3);
            if (cacheTerrainData)
                sc.quadBounds.reserve(cacheVerts / 4);
            // Compute centers from the original positions in the exact
            // gathered order, independent of the selected vertex layout.
            size_t center = 0;
            for (size_t l : kSortLayers) {
                const auto indices = layerIndices(l);
                for (size_t i = 0; i + 5 < indices.size(); i += 6) {
                    float c[3] = {0, 0, 0};
                    const float extent = std::numeric_limits<float>::infinity();
                    glm::vec3 lo(extent), hi(-extent);
                    for (uint32_t v : QuadSources(indices.data() + i, vertexLimit)) {
                        c[0] += verts[v].x;
                        c[1] += verts[v].y;
                        c[2] += verts[v].z;
                        if (cacheTerrainData) {
                            const glm::vec3 p{verts[v].x, verts[v].y, verts[v].z};
                            lo = glm::min(lo, p);
                            hi = glm::max(hi, p);
                        }
                    }
                    if (cacheTerrainData)
                        sc.quadBounds.push_back({lo, hi});
                    for (float x : c)
                        sc.centers[center++] = x * 0.25f;
                }
            }
            if (!lod && !extBytes && sc.layerQuads[1] && sc.ranges.size() == 1 && !sc.layerQuads[0] &&
                sc.ranges.front().quads == sc.layerQuads[1] &&
                SplitFlatSurface(verts, layerIndices(kSortLayers[1]), sc.order, 0, sc.surfaceY)) {
                sc.flatSurface = true;
                sc.ranges.clear();
                initialChanges[1].Include({0, sc.layerQuads[1]}, size_t{stride} * 4);
            } else if (sortKnown)
                initialChanges = SortQuads(sc, sortX, sortY, sortZ);
        }
        // Do not write translucent geometry twice into write-combined staging.
        // Layer order and offsets are identical to the shared index pattern.
        const auto stageLayers = [&](uint8_t* staged, size_t bytesPer, const uint8_t* cache,
                                     auto&& gatherLayer) {
            size_t cached = 0;
            for (size_t l = 0; l < kRenderLayerCount; ++l) {
                const uint32_t n = g.layerCount[l] / 6 * 4;
                if (!n)
                    continue;
                uint8_t* dst = staged + size_t{g.iOff[l] / 6 * 4 - g.vOff} * bytesPer;
                if (cache && (l == kSortLayers[0] || l == kSortLayers[1])) {
                    if (initialChanges[l == kSortLayers[0] ? 0 : 1])
                        StageQuadOrder(dst, cache, bytesPer * 4,
                                       std::span<const uint32_t>(sortCache->order).subspan(cached, n / 4));
                    else
                        std::memcpy(dst, cache + cached * 4 * bytesPer, size_t{n} * bytesPer);
                    cached += n / 4;
                } else {
                    gatherLayer(dst, l);
                }
            }
        };
        VertexInterval changed{0, g.vCount};
        if (reuse && !extBytes && !lod && !PERLIN_ENV("PERLIN_NO_SECTION_REUSE"))
            changed = ChangedVertices(it->second, g, tess.Sections());
        if (changed.begin < changed.end) {
            auto* staged = static_cast<uint8_t*>(gpu->StageTerrain(
                pg.vb, (uint64_t{g.vOff} + changed.begin) * stride,
                size_t{changed.end - changed.begin} * stride));
            if (!staged) {
                if (!reuse)
                    Free(g);
                return false;
            }
            if (changed.begin == 0 && changed.end == g.vCount) {
                stageLayers(staged, stride, sortCache ? sortCache->vertices.get() : nullptr, gather);
            } else {
                size_t cached = 0;
                for (size_t l = 0; l < kRenderLayerCount; ++l) {
                    const uint32_t start = g.iOff[l] / 6 * 4 - g.vOff;
                    const uint32_t n = g.layerCount[l] / 6 * 4;
                    const uint32_t begin = std::max(start, changed.begin);
                    const uint32_t end = std::min(start + n, changed.end);
                    if (begin >= end)
                        continue;
                    auto* dst = staged + size_t{begin - changed.begin} * stride;
                    if (sortCache && (l == kSortLayers[0] || l == kSortLayers[1])) {
                        // All translucent layers are always included in full.
                        const auto* cache = sortCache->vertices.get();
                        if (initialChanges[l == kSortLayers[0] ? 0 : 1])
                            StageQuadOrder(dst, cache, stride * 4,
                                           std::span<const uint32_t>(sortCache->order).subspan(cached, n / 4));
                        else
                            std::memcpy(dst, cache + cached * 4 * stride, size_t{n} * stride);
                        cached += n / 4;
                    } else if (verticesOrdered) {
                        std::memcpy(dst, tess.orderedVertices.data() + size_t{begin} * stride,
                                    size_t{end - begin} * stride);
                    } else {
                        const auto indices = layerIndices(l).subspan((begin - start) / 4 * 6, (end - begin) / 4 * 6);
                        GatherTerrainVertices(dst, verts, indices, stride, half, halfPosition);
                    }
                }
            }
        }
        if (!extra.empty())
            if (uint8_t* staged =
                    static_cast<uint8_t*>(gpu->StageBuffer(pg.ext, static_cast<uint64_t>(g.vOff) * extBytes,
                                                           static_cast<size_t>(g.vCount) * extBytes))) {
                stageLayers(staged, extBytes, sortCache ? sortCache->ext.get() : nullptr, gatherExt);
            }

        float lo = tess.boundsLo, hi = tess.boundsHi;
        if (!tess.boundsKnown) {
            lo = hi = verts[0].y;
            for (const Vertex& v : verts) {
                lo = std::min(lo, v.y);
                hi = std::max(hi, v.y);
            }
        }
        g.minY = lo;
        g.maxY = hi;
        g.atlasTiles = tess.AtlasTiles();

        const auto& secs = tess.Sections();
        if (secs.empty()) {
            Section whole{lo, hi, 0, {}, {}};
            for (size_t l = 0; l < kRenderLayerCount; l++) {
                whole.start[l] = 0;
                whole.count[l] = g.layerCount[l];
            }
            g.sections.push_back(whole);
        } else {
            g.sections.reserve(secs.size());
            for (const MeshSection& ms : secs) {
                Section section{
                    static_cast<float>(ms.sy * 16), static_cast<float>(ms.sy * 16 + 16), ms.sy, {}, {}};
                for (size_t l = 0; l < kRenderLayerCount; l++) {
                    section.start[l] = ms.start[l];
                    section.count[l] = ms.count[l];
                }
                section.revision = ms.revision;
                section.split = ms.split;
                section.faces = ms.faces;
                section.validFaceSplits = PreparedFaceSplits(section);
                g.sections.push_back(section);
            }
        }
        if (cacheTerrainData) {
            constexpr uint32_t indicesPerBatch = 4 * kIndicesPerQuad;
            g.sectionDepth.reserve(g.sections.size());
            for (const Section& sec : g.sections) {
                auto& depth = g.sectionDepth.emplace_back();
                const float initialExtent = std::numeric_limits<float>::infinity();
                depth.depthMin = glm::vec3(initialExtent);
                depth.depthMax = glm::vec3(-initialExtent);
                for (size_t layer = 0; layer < kRenderLayerCount; ++layer) {
                    const auto indices = layerIndices(layer);
                    const uint32_t begin = sec.start[layer], end = begin + sec.count[layer];
                    if (end > indices.size() || begin % kIndicesPerQuad || end % kIndicesPerQuad)
                        continue;
                    const size_t group = static_cast<size_t>(
                        std::ranges::find(kBoundedLayers, static_cast<RenderLayer>(layer)) -
                        kBoundedLayers.begin());
                    const bool subdivide = group < kBoundedLayers.size();
                    const uint32_t step = subdivide ? indicesPerBatch : end - begin;
                    if (subdivide)
                        depth.boundsFirst[group] = static_cast<uint32_t>(g.boundedRuns.size());
                    for (uint32_t first = begin; first < end; first += step) {
                        const uint32_t count = std::min(step, end - first);
                        BoundedTerrainRun run;
                        run.first = first;
                        run.count = count;
                        run.lo.fill(initialExtent);
                        run.hi.fill(-initialExtent);
                        for (uint32_t i = first; i < first + count; i += kIndicesPerQuad) {
                            for (uint32_t v : QuadSources(indices.data() + i, vertexLimit)) {
                                const std::array position{verts[v].x, verts[v].y, verts[v].z};
                                for (size_t axis = 0; axis < position.size(); ++axis) {
                                    run.lo[axis] = std::min(run.lo[axis], position[axis]);
                                    run.hi[axis] = std::max(run.hi[axis], position[axis]);
                                }
                            }
                        }
                        depth.depthMin = glm::min(depth.depthMin, glm::vec3(run.lo[0], run.lo[1], run.lo[2]));
                        depth.depthMax = glm::max(depth.depthMax, glm::vec3(run.hi[0], run.hi[1], run.hi[2]));
                        depth.depthBounds = true;
                        if (subdivide)
                            g.boundedRuns.push_back(run);
                    }
                    if (subdivide)
                        depth.boundsCount[group] =
                            static_cast<uint32_t>(g.boundedRuns.size()) - depth.boundsFirst[group];
                }
            }
        }
        g.cx = cx;
        g.cz = cz;
        g.size = size;
        g.version = version;
        if (!lod)
            g.sort = std::move(sortCache);
        {
            const auto& vis = tess.Visibility();
            if (!vis.empty() && vis.size() <= 32) {
                g.visMin = vis.front().sy;
                for (const SectionVis& v : vis)
                    g.conn.Append(v.conn);
            }
        }
        g.PrepareLayerRanges();
        if (!lod && !hiddenSections.empty())
            if (const auto hidden = hiddenSections.find(key); hidden != hiddenSections.end())
                g.HideSections(hidden->second);
        // Publish only after the replacement has been allocated and staged.
        g.surfaceRevision = ++meshEpoch;
        Note(key, lod);
        if (it != target.end()) {
            if (reuse) {
                Chunk& previous = it->second;
                if (previous.vCount > g.vCount)
                    pg.vb.Free(g.vOff + g.vCount, previous.vCount - g.vCount);
                pg.revision = ++pageRevision;
                previous.page = -1;
            }
            EraseMesh(target, it, lod);
        }
        if (!lod)
            generation++;
        Chunk& stored = target[key] = std::move(g);
        if (!lod)
            IndexChunk(stored);
        if (lod)
            LodAdd(stored);
        return true;
    }

    std::array<QuadUploadRanges, 2> ChunkMeshStore::SortQuads(SortCache& sc, float x, float y,
                                                              float z) const {
        const size_t quadBytes = size_t{sc.stride} * 4;
        const size_t extQuad = sc.ext ? static_cast<size_t>(extBytes) * 4 : 0;
        static thread_local std::vector<QuadSortKey> keys;
        static thread_local std::vector<uint32_t> scratch;
        std::array<QuadUploadRanges, 2> changed{};
        for (const SortCache::Range& r : sc.ranges) {
            if (r.quads < 2)
                continue;
            keys.resize(r.quads);
            for (uint32_t i = 0; i < r.quads; i++) {
                const float* c = &sc.centers[size_t{sc.order[r.quad + i]} * 3];
                const float dx = c[0] - x, dy = c[1] - y, dz = c[2] - z;
                keys[i] = {dx * dx + dy * dy + dz * dz, i};
            }
            const QuadSpan span = SortQuadKeys(keys);
            if (!span)
                continue;
            const size_t layer = r.quad < sc.layerQuads[0] ? 0 : 1;
            const uint32_t layerQuad = r.quad - (layer ? sc.layerQuads[0] : 0);
            IncludeMovedQuads(changed[layer], layerQuad, keys, span, quadBytes + extQuad);
            PermuteQuadSpan(sc.order.data() + r.quad, 1, keys, span, scratch);
        }
        sc.x = x;
        sc.y = y;
        sc.z = z;
        return changed;
    }

    void ChunkMeshStore::ResortTranslucent(float x, float y, float z) {
        // Rotation alone cannot affect the distance-based sort. After an
        // exhaustive pass, an identical position/mesh epoch has no due work.
        if (sortKnown && sortSettled && sortEpoch == meshEpoch && x == sortX && y == sortY && z == sortZ)
            return;
        sortSettled = false;
        sortX = x;
        sortY = y;
        sortZ = z;
        sortKnown = true;
        if (!gpu)
            return;
        static constexpr float kRadius = TranslucentNeighborhood::radius;
        static constexpr float kMove = 1.0f;
        static constexpr size_t kBudgetBytes = 512u << 10;
        static thread_local std::vector<std::pair<float, const Chunk*>> due;
        due.clear();
        const auto lookup = [&](int cx, int cz) {
            const auto it = chunks.find(Key(cx, cz));
            return it == chunks.end() ? SIZE_MAX : it->second.blendIndex;
        };
        sortNeighborhood.ForEach(x, z, meshEpoch, blended.size(), lookup, [&](size_t index) {
            const Candidate& bounds = blended[index];
            // Only full-resolution columns enter this list. Reject out-of-range
            // columns before following either the mesh or its sort-cache pointer.
            const float dx = bounds.cx * 16.0f + 8.0f - x;
            const float dz = bounds.cz * 16.0f + 8.0f - z;
            const float dy = std::clamp(y, bounds.minY, bounds.maxY) - y;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > kRadius * kRadius)
                return;
            const Chunk* c = bounds.chunk;
            if (!c->sort || c->sort->flatSurface || c->page < 0)
                return;
            const SortCache& sc = *c->sort;
            const float mx = sc.x - x, my = sc.y - y, mz = sc.z - z;
            if (mx * mx + my * my + mz * mz < kMove * kMove)
                return;
            due.push_back({d2, c});
        });
        sortEpoch = meshEpoch;
        sortSettled = true;
        if (due.empty())
            return;
        std::sort(due.begin(), due.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
        // Charge CPU work even if a sort finds no changes to upload.
        // Finish a whole column before yielding so a draw never sees a
        // half-permuted buffer. Always admit the closest due column.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(350);
        size_t spent = 0;
        bool firstColumn = true;
        for (const auto& [d2, c] : due) {
            if (spent >= kBudgetBytes || (!firstColumn && std::chrono::steady_clock::now() >= deadline)) {
                sortSettled = false; // Deferred chunks must still be visited next frame.
                break;
            }
            firstColumn = false;
            SortCache& sc = *c->sort;
            const auto changed = SortQuads(sc, x, y, z);
            if (!changed[0] && !changed[1])
                continue;
            ++translucentRevision;
            Page& pg = pages[static_cast<size_t>(c->page)];
            // Keep the existing sorting budget/schedule, even though unchanged
            // layers no longer need a GPU upload.
            uint32_t at = 0;
            for (int s = 0; s < 2; s++) {
                const uint32_t n = sc.layerQuads[s] * 4;
                if (!n)
                    continue;
                const bool uploadExt = sc.ext && pg.ext.Buffer();
                for (const QuadSpan span : changed[s].Spans()) {
                    const size_t first = size_t{span.first} * 4;
                    const size_t count = size_t{span.Count()} * 4;
                    const auto order =
                        std::span<const uint32_t>(sc.order).subspan((at + first) / 4, count / 4);
                    const uint64_t vertex = uint64_t{sc.firstVertex[s]} + first;
                    if (auto* dst = static_cast<uint8_t*>(
                            gpu->StageBuffer(pg.vb, vertex * sc.stride, count * sc.stride)))
                        StageQuadOrder(dst, sc.vertices.get(), size_t{sc.stride} * 4, order);
                    else
                        sc.boundsOrderReliable = false;
                    if (uploadExt) {
                        if (auto* dst = static_cast<uint8_t*>(
                                gpu->StageBuffer(pg.ext, vertex * extBytes, count * extBytes)))
                            StageQuadOrder(dst, sc.ext.get(), size_t{extBytes} * 4, order);
                    }
                }
                spent += static_cast<size_t>(n) * (sc.stride + (uploadExt ? extBytes : 0));
                at += n;
            }
        }
    }

}
