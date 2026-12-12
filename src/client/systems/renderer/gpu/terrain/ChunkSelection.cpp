#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/gpu/ChunkMeshStore.hpp"
#include "util/Env.hpp"
#include "client/systems/renderer/gpu/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/TerrainGather.hpp"
#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/ArenaEvacuation.hpp"
#include "client/systems/renderer/gpu/ArenaMaintenancePolicy.hpp"
#include "client/systems/gfx/QuadIndices.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace perlin::gpu {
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
        return static_cast<uint64_t>(patternQuads) * 6 * sizeof(uint32_t) +
               (localPattern.Buffer() ? uint64_t{kLocalIndexCount} * sizeof(uint16_t) : 0);
    }

    bool ChunkMeshStore::SectionReached(int sx, int sy, int sz, bool caveCulling) const {
        if (!caveCulling)
            return true;
        const auto it = chunks.find(Key(sx, sz));
        if (it == chunks.end() || it->second.secVis == ~0u)
            return true;
        const int bit = sy - it->second.visMin;
        return bit < 0 || bit >= 32 || (it->second.secVis & (1u << bit)) != 0;
    }

    void ChunkMeshStore::ClearSelections() {
        // These calls accompany a world/mesh-format reset, not an individual mesh upload. Give back
        // peak-world capacities here; ordinary queries retain them to avoid per-frame allocations.
        for (SelectionCache& selection : selections)
            selection = SelectionCache{};
        // World/format reset: no reason to retain the previous world's BFS high-water scratch.
        std::vector<const Chunk*>().swap(caveGrid);
        caveTraversal = CaveTraversal{};
    }

    void ChunkMeshStore::Select(const Frustum& frustum, float camX, float camY, float camZ, int cullRadius,
                                bool caveCulling, double now, bool translucentOnly) {
        // UpdateCave has its own time/generation gate. It must run before the cache check so a delayed
        // connectivity refresh invalidates selection even when the camera and mesh epoch are unchanged.
        if (caveCulling && !chunks.empty())
            UpdateCave(camX, camY, camZ, now);
        selected = translucentOnly ? 1 : 0;
        SelectionCache& selection = selections[selected];
        const std::array<float, 3> camera{camX, camY, camZ};
        if (selection.valid && selection.meshEpoch == meshEpoch && selection.caveEpoch == caveEpoch &&
            selection.radius == cullRadius && selection.caveCulling == caveCulling &&
            std::memcmp(selection.camera.data(), camera.data(), sizeof(camera)) == 0 &&
            std::memcmp(selection.frustum.planes, frustum.planes, sizeof(frustum.planes)) == 0) {
            selection.reused = true;
            return;
        }
        selection.valid = false;
        selection.reused = false;
        selection.meshEpoch = meshEpoch;
        selection.caveEpoch = caveEpoch;
        selection.frustum = frustum;
        selection.camera = camera;
        selection.radius = cullRadius;
        selection.caveCulling = caveCulling;
        for (RunCache& cache : selection.runs)
            cache.valid = false;
        selectionBuilds++;
        auto& visible = selection.visible;
        auto& visibleSections = selection.sections;
        const auto hasBlend = [](const Chunk& g) {
            return g.layerCount[static_cast<size_t>(RenderLayer::Translucent)] ||
                   g.layerCount[static_cast<size_t>(RenderLayer::TranslucentCull)];
        };
        visible.clear();
        visibleSections.clear();
        if (chunks.empty() && lods.empty()) {
            selection.valid = true;
            return;
        }
        const int cullCx = static_cast<int>(std::floor(camX / 16.0f)),
                  cullCz = static_cast<int>(std::floor(camZ / 16.0f));
        const auto consider = [&](const Chunk& g) {
            if (g.page < 0 || g.sections.empty())
                return;
            if (cullRadius > 0) {
                if (!InJavaViewDistance(cullCx, cullCz, g.cx, g.cz, cullRadius))
                    return;
            }
            const float x0 = g.cx * 16.0f, z0 = g.cz * 16.0f;
            const uint8_t mask =
                FrustumPlaneMask(frustum.planes, x0, g.minY, z0, x0 + 16.0f, g.maxY, z0 + 16.0f);
            if (mask == kFrustumOutside)
                return;
            const float dx = x0 + 8.0f - camX, dz = z0 + 8.0f - camZ;
            visible.push_back({dx * dx + dz * dz, &g, mask && g.size != 16 ? kAllFrustumPlanes : mask});
        };
        if (translucentOnly) {
            for (const Chunk* chunk : blended)
                consider(*chunk);
        } else {
            for (const auto& entry : chunks)
                consider(entry.second);
        }

        std::ranges::sort(visible, [](const Visible& x, const Visible& y) {
            return x.distance < y.distance;
        });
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
                    mask = FrustumPlaneMask(frustum.planes, x0, g->minY, z0, x0 + s, g->maxY, z0 + s);
                    if (mask == kFrustumOutside)
                        continue;
                }
                const float dx = x0 + s * 0.5f - camX, dz = z0 + s * 0.5f - camZ;
                visible.push_back({dx * dx + dz * dz, g, mask});
            }
        }
        std::sort(visible.begin() + static_cast<std::ptrdiff_t>(realCount), visible.end(),
                  [](const Visible& x, const Visible& y) {
                      if (x.chunk->page != y.chunk->page)
                          return x.chunk->page < y.chunk->page;
                      return x.chunk->iOff[0] < y.chunk->iOff[0];
                  });
        for (Visible& item : visible) {
            const Chunk& g = *item.chunk;
            const float x0 = g.cx * static_cast<float>(g.size), z0 = g.cz * static_cast<float>(g.size);
            const float extent = static_cast<float>(g.size);
            item.secBegin = static_cast<uint32_t>(visibleSections.size());
            for (const Section& sec : g.sections) {
                if (caveCulling && g.secVis != ~0u) {
                    const int bit = sec.sy - g.visMin;
                    if (bit >= 0 && bit < 32 && !(g.secVis & (1u << bit)))
                        continue;
                }
                if (!FrustumSectionVisible(frustum.planes, item.planeMask, x0, g.minY, g.maxY, z0, sec.minY,
                                           sec.maxY, x0 + extent, z0 + extent))
                    continue;
                visibleSections.push_back(&sec);
            }
            item.secEnd = static_cast<uint32_t>(visibleSections.size());
        }
        selection.valid = true;
    }

    void ChunkMeshStore::BuildCullRecords(RenderLayer layer, std::vector<CullRecord>& records,
                                          std::vector<CullBucket>& buckets, bool caveCulling,
                                          bool append) const {
        if (!append)
            records.clear();
        buckets.clear();
        const size_t base = records.size();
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
                if (caveCulling && !lod && g.secVis != ~0u) {
                    const int bit = sec.sy - g.visMin;
                    if (bit >= 0 && bit < 32 && !(g.secVis & (1u << bit)))
                        r.flags |= 1u;
                }
                if (lod)
                    r.flags |= 2u;
                // The final shader record's reserved word can hold the page
                // during sorting, then be cleared before upload. No second
                // array of full records or layer-to-global copy is required.
                r.pad = static_cast<uint32_t>(g.page);
                records.push_back(r);
            }
        };
        for (const auto& entry : chunks)
            add(entry.second, false);
        for (const auto& entry : lods)
            add(entry.second, true);
        std::sort(records.begin() + static_cast<std::ptrdiff_t>(base), records.end(),
                  [](const CullRecord& a, const CullRecord& b) {
                      return a.pad != b.pad ? a.pad < b.pad : a.first < b.first;
                  });
        for (size_t i = base; i < records.size(); ++i) {
            CullRecord& r = records[i];
            if (buckets.empty() || buckets.back().page != r.pad)
                buckets.push_back({r.pad, static_cast<uint32_t>(i), 0});
            buckets.back().count++;
            r.pad = 0;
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
            runBuilds++;
        }
        return cache.runs;
    }

    void ChunkMeshStore::BuildRuns(const SelectionCache& selection, RenderLayer layer, bool farToNear,
                                   std::vector<Run>& out, const float* faceCamera) const {
        out.clear();
        const auto& visible = selection.visible;
        const auto& visibleSections = selection.sections;
        const size_t slot = static_cast<size_t>(layer);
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
            for (uint32_t i = item.secBegin; i < item.secEnd; i++) {
                const Section& sec = *visibleSections[i];
                if (!sec.count[slot])
                    continue;
                const uint32_t first = g.iOff[slot] + sec.start[slot];
                if (faceCamera && split >= 0 && sec.split) {
                    const auto& faces = sec.faces[static_cast<size_t>(split)];
                    uint32_t sum = 0;
                    for (uint32_t n : faces)
                        sum += n;
                    if (sum == sec.count[slot]) {
                        // Face groups: 0 +x, 1 +y, 2 +z, 3 any, 4 -z, 5 -y, 6 -x, by the side the camera must be on.
                        constexpr float m = 0.5f;
                        const float s = static_cast<float>(g.size);
                        const float x0 = static_cast<float>(g.cx) * s, z0 = static_cast<float>(g.cz) * s;
                        const float* c = faceCamera;
                        uint32_t mask = 1u << 3;
                        if (c[0] > x0 - m)
                            mask |= 1u << 0;
                        if (c[1] > sec.minY - m)
                            mask |= 1u << 1;
                        if (c[2] > z0 - m)
                            mask |= 1u << 2;
                        if (c[2] < z0 + s + m)
                            mask |= 1u << 4;
                        if (c[1] < sec.maxY + m)
                            mask |= 1u << 5;
                        if (c[0] < x0 + s + m)
                            mask |= 1u << 6;
                        uint32_t offset = first;
                        for (int k = 0; k < kFaceGroups; k++) {
                            const uint32_t n = faces[static_cast<size_t>(k)];
                            if (n && (mask & (1u << k)))
                                push(static_cast<uint32_t>(g.page), offset, n);
                            offset += n;
                        }
                        continue;
                    }
                }
                push(static_cast<uint32_t>(g.page), first, sec.count[slot]);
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

    void ChunkMeshStore::UpdateCave(float camX, float camY, float camZ, double now) {
        const int ccx = static_cast<int>(std::floor(camX / 16.0f)),
                  ccz = static_cast<int>(std::floor(camZ / 16.0f));
        const int csy = static_cast<int>(std::floor(camY / 16.0f));
        const bool camMoved = caveCam[0] != ccx || caveCam[1] != csy || caveCam[2] != ccz;
        if (!camMoved) {
            if (caveGeneration == generation)
                return;
            if (now - caveLastRun < 0.15)
                return;
        }
        caveLastRun = now;
        caveEpoch++;

        int minX = INT_MAX, maxX = INT_MIN, minZ = INT_MAX, maxZ = INT_MIN, minS = INT_MAX, maxS = INT_MIN;
        bool allData = true;
        for (auto& entry : chunks) {
            Chunk& g = entry.second;
            g.secVis = ~0u;
            if (g.conn.empty()) {
                allData = false;
                continue;
            }
            minX = std::min(minX, g.cx);
            maxX = std::max(maxX, g.cx);
            minZ = std::min(minZ, g.cz);
            maxZ = std::max(maxZ, g.cz);
            minS = std::min(minS, g.visMin);
            maxS = std::max(maxS, g.visMin + static_cast<int>(g.conn.size()) - 1);
        }
        caveGeneration = generation;
        caveCam[0] = ccx;
        caveCam[1] = csy;
        caveCam[2] = ccz;
        if (!allData || minX > maxX || minS > maxS)
            return;
        minS = std::min(minS, csy);
        maxS = std::max(maxS, csy);
        if (ccx < minX || ccx > maxX || ccz < minZ || ccz > maxZ)
            return;
        const int W = maxX - minX + 1, D = maxZ - minZ + 1, H = maxS - minS + 1;
        if (H > 32)
            return;

        caveGrid.assign(static_cast<size_t>(W) * D, nullptr);
        for (const auto& entry : chunks)
            caveGrid[static_cast<size_t>(entry.second.cz - minZ) * W + (entry.second.cx - minX)] =
                &entry.second;

        const auto reached = caveTraversal.Walk(W, D, H, ccx - minX, ccz - minZ, csy - minS,
                                                [&](size_t column, int section) -> uint16_t {
                                                    const Chunk* g = caveGrid[column];
                                                    if (!g)
                                                        return 0x7fffu;
                                                    const int i = section + minS - g->visMin;
                                                    if (i < 0 || i >= static_cast<int>(g->conn.size()))
                                                        return 0x7fffu;
                                                    return g->conn[static_cast<size_t>(i)];
                                                });
        for (auto& entry : chunks) {
            Chunk& g = entry.second;
            const uint32_t col = reached[static_cast<size_t>(g.cz - minZ) * W + (g.cx - minX)];
            const int shift = g.visMin - minS;
            g.secVis = shift >= 0 ? (col >> shift) : (col << -shift);
        }
    }
}
