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

namespace perlin::gpu {
    void ChunkMeshStore::Upload(MeshMap& target, int64_t key, bool lod, int cx, int cz, int size,
                                const Tessellator& tess, uint64_t version) {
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
            return;
        }
        if (it != target.end() && it->second.version == version)
            return;
        meshEpoch++;
        Note(key, lod);
        if (it != target.end())
            EraseMesh(target, it, lod);

        Chunk g;
        uint32_t quads = 0;
        for (size_t l = 0; l < kRenderLayerCount; l++) {
            g.layerCount[l] = static_cast<uint32_t>(tess.Indices(static_cast<RenderLayer>(l)).size() / 6 * 6);
            quads += g.layerCount[l] / 6;
        }
        if (!quads)
            return;
        g.vCount = quads * 4;
        const auto layout = halfUvPacking && vertexStride == kCompactVertexBytes && !extBytes
                                ? PreparedHalfTerrainLayout(tess, halfPositionPacking)
                                : HalfTerrainLayout{};
        bool half = layout.uv;
        bool halfPosition = layout.position;
        uint32_t stride = halfPosition ? kHalfPositionVertexBytes : half ? kHalfUvVertexBytes : vertexStride;
        if (!Alloc(g.vCount, g, stride)) {
            // Additional layout pools may not fit the memory budget. Fall
            // back to the next exact layout before abandoning the upload.
            if (halfPosition) {
                halfPosition = false;
                stride = kHalfUvVertexBytes;
            } else if (half) {
                half = false;
                stride = vertexStride;
            } else
                return;
            if (!Alloc(g.vCount, g, stride)) {
                if (!half)
                    return;
                half = false;
                stride = vertexStride;
                if (!Alloc(g.vCount, g, stride))
                    return;
            }
        }
        if (!EnsurePattern((g.vOff + g.vCount) / 4)) {
            Free(g);
            return;
        }
        Page& pg = pages[static_cast<size_t>(g.page)];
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

        static constexpr size_t kSortLayers[2] = {static_cast<size_t>(RenderLayer::Translucent),
                                                  static_cast<size_t>(RenderLayer::TranslucentCull)};
        std::shared_ptr<SortCache> sortCache;
        if (g.layerCount[kSortLayers[0]] || g.layerCount[kSortLayers[1]]) {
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
        const auto gather = [&](uint8_t* out, size_t layer) {
            GatherTerrainVertices(out, verts, layerIndices(layer), stride, half, halfPosition);
        };
        std::span<const uint8_t> extra;
        if (extBytes && extConvert && pg.ext.Buffer()) {
            static thread_local std::vector<uint8_t> fallback;
            extra = extConvert(tess, fallback);
            if (extra.size() != static_cast<size_t>(vertexLimit) * extBytes)
                extra = {};
        }
        const auto gatherExt = [&](uint8_t* out, size_t layer) {
            GatherTerrainBytes(out, extra.data(), vertexLimit, layerIndices(layer), extBytes, extBytes);
        };
        if (sortCache) {
            SortCache& sc = *sortCache;
            const uint32_t cacheVerts = (sc.layerQuads[0] + sc.layerQuads[1]) * 4;
            sc.vertices.resize(static_cast<size_t>(cacheVerts) * stride);
            if (!extra.empty())
                sc.ext.resize(static_cast<size_t>(cacheVerts) * extBytes);
            uint32_t at = 0;
            for (int s = 0; s < 2; s++) {
                const uint32_t n = sc.layerQuads[s] * 4;
                if (!n)
                    continue;
                gather(sc.vertices.data() + static_cast<size_t>(at) * stride, kSortLayers[s]);
                if (!sc.ext.empty())
                    gatherExt(sc.ext.data() + static_cast<size_t>(at) * extBytes, kSortLayers[s]);
                at += n;
            }
            sc.order.resize(cacheVerts / 4);
            std::iota(sc.order.begin(), sc.order.end(), 0u);
            sc.centers.resize(static_cast<size_t>(cacheVerts / 4) * 3);
            // Compute centers from the original positions in the exact
            // gathered order, independent of the selected vertex layout.
            size_t center = 0;
            for (size_t l : kSortLayers) {
                const auto indices = layerIndices(l);
                for (size_t i = 0; i + 5 < indices.size(); i += 6) {
                    float c[3] = {0, 0, 0};
                    for (uint32_t v : QuadSources(indices.data() + i, vertexLimit)) {
                        c[0] += verts[v].x;
                        c[1] += verts[v].y;
                        c[2] += verts[v].z;
                    }
                    for (float x : c)
                        sc.centers[center++] = x * 0.25f;
                }
            }
            if (sortKnown)
                SortQuads(sc, sortX, sortY, sortZ);
        }
        // Do not write translucent geometry twice into write-combined staging.
        // Layer order and offsets are identical to the shared index pattern.
        const auto stageLayers = [&](uint8_t* staged, size_t bytesPer, const std::vector<uint8_t>* cache,
                                     auto&& gatherLayer) {
            size_t cached = 0;
            for (size_t l = 0; l < kRenderLayerCount; ++l) {
                const uint32_t n = g.layerCount[l] / 6 * 4;
                if (!n)
                    continue;
                uint8_t* dst = staged + size_t{g.iOff[l] / 6 * 4 - g.vOff} * bytesPer;
                if (cache && (l == kSortLayers[0] || l == kSortLayers[1])) {
                    StageQuadOrder(dst, cache->data(), bytesPer * 4,
                                   std::span<const uint32_t>(sortCache->order).subspan(cached, n / 4));
                    cached += n / 4;
                } else {
                    gatherLayer(dst, l);
                }
            }
        };
        if (uint8_t* staged = static_cast<uint8_t*>(gpu->StageBuffer(
                pg.vb, static_cast<uint64_t>(g.vOff) * stride, static_cast<size_t>(g.vCount) * stride))) {
            stageLayers(staged, stride, sortCache ? &sortCache->vertices : nullptr, gather);
        }
        if (!extra.empty())
            if (uint8_t* staged =
                    static_cast<uint8_t*>(gpu->StageBuffer(pg.ext, static_cast<uint64_t>(g.vOff) * extBytes,
                                                           static_cast<size_t>(g.vCount) * extBytes))) {
                stageLayers(staged, extBytes, sortCache ? &sortCache->ext : nullptr, gatherExt);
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
                section.split = ms.split;
                section.faces = ms.faces;
                section.validFaceSplits = PreparedFaceSplits(section);
                g.sections.push_back(section);
            }
        }
        g.PrepareLayerRanges();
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
        if (!lod)
            generation++;
        Chunk& stored = target[key] = std::move(g);
        if (!lod)
            IndexChunk(stored);
        if (lod)
            LodAdd(stored);
    }

    std::array<QuadUploadRanges, 2> ChunkMeshStore::SortQuads(SortCache& sc, float x, float y,
                                                              float z) const {
        const size_t quadBytes = size_t{sc.stride} * 4;
        const size_t extQuad = sc.ext.empty() ? 0 : static_cast<size_t>(extBytes) * 4;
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
            if (!c->sort || c->page < 0)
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
                const bool uploadExt = !sc.ext.empty() && pg.ext.Buffer();
                for (const QuadSpan span : changed[s].Spans()) {
                    const size_t first = size_t{span.first} * 4;
                    const size_t count = size_t{span.Count()} * 4;
                    const auto order =
                        std::span<const uint32_t>(sc.order).subspan((at + first) / 4, count / 4);
                    const uint64_t vertex = uint64_t{sc.firstVertex[s]} + first;
                    if (auto* dst = static_cast<uint8_t*>(
                            gpu->StageBuffer(pg.vb, vertex * sc.stride, count * sc.stride)))
                        StageQuadOrder(dst, sc.vertices.data(), size_t{sc.stride} * 4, order);
                    if (uploadExt) {
                        if (auto* dst = static_cast<uint8_t*>(
                                gpu->StageBuffer(pg.ext, vertex * extBytes, count * extBytes)))
                            StageQuadOrder(dst, sc.ext.data(), size_t{extBytes} * 4, order);
                    }
                }
                spent += static_cast<size_t>(n) * (sc.stride + (uploadExt ? extBytes : 0));
                at += n;
            }
        }
    }

}
