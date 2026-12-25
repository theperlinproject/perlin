#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "util/Env.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainGather.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/terrain/ArenaEvacuation.hpp"
#include "client/systems/renderer/gpu/terrain/ArenaMaintenancePolicy.hpp"
#include "client/systems/gfx/QuadIndices.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace perlin::gpu {
    namespace {
        constexpr uint64_t kBlockBytes = 256ull << 20;
        constexpr uint64_t kMinBlockBytes = 16ull << 20;

        bool Ready(const std::future<Arena>& task) {
            return task.valid() && task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        }

        Arena TakeArena(std::future<Arena>& task) {
            try {
                return task.get();
            } catch (const std::exception&) {
                // A failed speculative allocation must not abort a frame or shutdown.
                return {};
            }
        }
    }

    void ChunkMeshStore::PrefetchTerrain() {
        if (!gpu || extBytes || trimFrames || memoryPressure || SafeModeLevel().load() ||
            gpu->Api() != conduit::api::d3d12 || gpu->Settings().validation ||
            gpu->Caps().adapter.type != conduit::adapter_type::integrated ||
            PERLIN_ENV("PERLIN_NO_TERRAIN_PREFETCH"))
            return;
        const bool wantIndices = !pattern.Buffer() && !nextIndices.valid();
        const bool wantVertices = !nextVertices.valid() && std::ranges::none_of(pages, [](const Page& p) {
            return p.live && !p.retiring && p.vb.Unused();
        });
        if (!wantVertices && !wantIndices)
            return;
        auto* device = &gpu->Dev();
        const auto budget = device->query_memory_budget();
        if (!TerrainPrefetchBudget(budget.valid, budget.device_budget, budget.device_usage))
            return;
        // Only device resource creation runs on workers. Publication, transitions,
        // uploads and destruction remain ordered on the render thread.
        try {
            if (wantVertices)
                nextVertices = std::async(std::launch::async, [device] {
                    Arena arena;
                    arena.Create(*device, static_cast<uint32_t>(SharedTerrainPageBytes(kBlockBytes)), 1,
                                 conduit::buffer_usage::vertex | conduit::buffer_usage::storage,
                                 "chunk vertices");
                    return arena;
                });
            if (wantIndices)
                nextIndices = std::async(std::launch::async, [device] {
                    Arena arena;
                    constexpr uint32_t quads = SharedTerrainPatternQuads(kHalfPositionVertexBytes);
                    arena.Create(*device, quads * 6, sizeof(uint32_t),
                                 conduit::buffer_usage::index | conduit::buffer_usage::storage,
                                 "terrain quad indices");
                    return arena;
                });
        } catch (const std::exception&) {
            // Thread creation is optional. The normal allocation path remains available.
        }
    }

    void ChunkMeshStore::DiscardPrefetch(bool wait) {
        for (auto* task : {&nextVertices, &nextIndices}) {
            if (!task->valid() || (!wait && !Ready(*task)))
                continue;
            auto unused = TakeArena(*task);
            if (unused.Buffer())
                unused.Destroy(gpu->Dev());
        }
    }

    void ChunkMeshStore::Shutdown() {
        DiscardPrefetch(true);
        Clear();
        if (!gpu)
            return;
        for (Page& p : pages) {
            gpu->ForgetBuffer(p.vb.Buffer());
            gpu->ForgetBuffer(p.ext.Buffer());
            p.vb.Destroy(gpu->Dev());
            p.ext.Destroy(gpu->Dev());
        }
        pages.clear();
        gpu->ForgetBuffer(pattern.Buffer());
        gpu->ForgetBuffer(localPattern.Buffer());
        pattern.Destroy(gpu->Dev());
        localPattern.Destroy(gpu->Dev());
        patternQuads = 0;
        for (auto& [old, frames] : retiredPatterns) {
            gpu->ForgetBuffer(old.Buffer());
            old.Destroy(gpu->Dev());
        }
        retiredPatterns.clear();
    }

    bool ChunkMeshStore::EnsurePattern(uint32_t quads) {
        if (quads <= patternQuads && pattern.Buffer())
            return true;
        frame::ProfileScope stage(frame::Profiler::TerrainIndices);
        if (quads > UINT32_MAX - 4095u)
            return false;
        // Grow with occupied ranges rather than the full reserved vertex page.
        // Geometric growth prevents a fresh index upload on every chunk.
        const uint64_t limit = UINT32_MAX / 6u;
        const uint64_t rounded = (uint64_t{quads} + 4095u) & ~uint64_t{4095u};
        if (rounded > limit)
            return false;
        // Grow the initialized portion independently of GPU capacity. A
        // larger page must not regenerate and stage every preceding index.
        if (pattern.Buffer() && rounded <= pattern.Capacity() / 6u) {
            const uint32_t end = static_cast<uint32_t>(rounded);
            constexpr uint64_t stride = 6u * sizeof(uint32_t);
            auto* dst = gpu->StageBuffer(pattern, patternQuads * stride, (end - patternQuads) * stride);
            if (!dst)
                return false;
            WriteQuadSuffix(dst, patternQuads, end);
            patternQuads = end;
            ++meshEpoch;
            return true;
        }
        uint64_t reserved = rounded;
        for (const Page& page : pages)
            if (page.live)
                reserved = std::max(reserved, (uint64_t{page.vb.Capacity()} / 4 + 4095u) & ~uint64_t{4095u});
        const uint32_t want = static_cast<uint32_t>(
            std::min({limit, reserved, std::max({rounded, uint64_t{16384}, uint64_t{patternQuads} * 2})}));
        conduit::device& dev = gpu->Dev();
        // Build directly into upload staging, keeping the previous index pattern
        // valid until the replacement is successfully allocated.
        Arena next;
        const auto usage = gpu->SeparateIndexBuffers()
                               ? conduit::buffer_usage::index
                               : conduit::buffer_usage::index | conduit::buffer_usage::storage;
        const bool sharedD3D = gpu->Api() == conduit::api::d3d12 &&
                               gpu->Caps().adapter.type == conduit::adapter_type::integrated;
        const auto capacity = static_cast<uint32_t>(
            PatternCapacity(want, std::min(limit, reserved), memoryPressure, sharedD3D));
        if (Ready(nextIndices)) {
            auto warm = TakeArena(nextIndices);
            if (warm.Buffer() && warm.Capacity() >= capacity * 6 && !memoryPressure && !trimFrames)
                next = std::move(warm);
            else if (warm.Buffer())
                warm.Destroy(dev);
        }
        if (!next.Buffer() &&
            !next.Create(dev, capacity * 6, sizeof(uint32_t), usage, "terrain quad indices") &&
            (capacity == want ||
             !next.Create(dev, want * 6, sizeof(uint32_t), usage, "terrain quad indices")))
            return false;
        gpu->MarkFreshBuffer(next.Buffer());
        // Only the occupied part is needed now. The rest follows in small steps.
        const uint32_t occupied =
            static_cast<uint32_t>(std::min(uint64_t{want}, std::max(rounded, uint64_t{16384})));
        auto* data = static_cast<uint8_t*>(
            gpu->StageBuffer(next, 0, static_cast<uint64_t>(occupied) * 6 * sizeof(uint32_t)));
        if (!data) {
            gpu->ForgetBuffer(next.Buffer());
            next.Destroy(dev);
            return false;
        }
        WriteQuadIndices(data, 0, occupied);
        if (pattern.Buffer())
            retiredPatterns.push_back({std::move(pattern), 0});
        pattern = std::move(next);
        patternQuads = occupied;
        meshEpoch++;
        return true;
    }

    bool ChunkMeshStore::EnsureLocalPattern() {
        if (localPattern.Buffer())
            return true;
        Arena next;
        const auto usage = conduit::buffer_usage::index;
        if (!next.Create(gpu->Dev(), kLocalIndexCount, sizeof(uint16_t), usage, "local terrain quad indices"))
            return false;
        gpu->MarkFreshBuffer(next.Buffer());
        auto* dst =
            static_cast<uint8_t*>(gpu->StageBuffer(next, 0, uint64_t{kLocalIndexCount} * sizeof(uint16_t)));
        if (!dst) {
            gpu->ForgetBuffer(next.Buffer());
            next.Destroy(gpu->Dev());
            return false;
        }
        for (uint32_t q = 0; q < kLocalQuadCount; ++q) {
            const uint16_t b = static_cast<uint16_t>(q * 4);
            const uint16_t indices[6] = {b, uint16_t(b + 1), uint16_t(b + 2),
                                         b, uint16_t(b + 2), uint16_t(b + 3)};
            std::memcpy(dst + size_t{q} * sizeof(indices), indices, sizeof(indices));
        }
        localPattern = std::move(next);
        return true;
    }

    void ChunkMeshStore::SetVertexStride(uint32_t bytes) {
        if (bytes == vertexStride)
            return;
        DropPages();
        vertexStride = bytes;
    }

    void ChunkMeshStore::SetHalfUvPacking(bool enabled, bool positions) {
        positions &= enabled;
        if (std::ranges::any_of(pages, [&](const Page& page) {
                if (!page.live)
                    return false;
                const auto stride = page.vb.ElementBytes();
                return (!enabled && stride == kHalfUvVertexBytes) ||
                       (!positions && stride == kHalfPositionVertexBytes);
            }))
            DropPages();
        halfUvPacking = enabled;
        halfPositionPacking = positions;
    }

    void ChunkMeshStore::SetExtension(uint32_t bytesPerVertex, ExtendFn convert) {
        if (bytesPerVertex == extBytes && static_cast<bool>(convert) == static_cast<bool>(extConvert)) {
            extConvert = std::move(convert);
            return;
        }
        DropPages();
        extBytes = bytesPerVertex;
        extConvert = std::move(convert);
    }

    void ChunkMeshStore::ClearMeshData() {
        chunks.clear();
        std::vector<Candidate>().swap(candidates);
        std::vector<Candidate>().swap(blended);
        lods.clear();
        lodGroups.clear();
        ClearSelections();
    }

    void ChunkMeshStore::DropPages() {
        DiscardPrefetch(true);
        trimFrames = trimCopyDelay = residencyTick = memoryProbeTick = 0;
        memoryPressure = false;
        ClearMeshData();
        NoteAll();
        if (gpu) {
            gpu->Dev().wait_idle();
            for (Page& p : pages) {
                if (!p.live)
                    continue;
                gpu->ForgetBuffer(p.vb.Buffer());
                gpu->ForgetBuffer(p.ext.Buffer());
                p.vb.Destroy(gpu->Dev());
                p.ext.Destroy(gpu->Dev());
                p.live = false;
            }
        }
        pages.clear();
        generation++;
        meshEpoch++;
        formatEpoch++;
    }

    void ChunkMeshStore::Clear() {
        trimFrames = trimCopyDelay = 0;
        meshEpoch++;
        NoteAll();
        ClearMeshData();

        for (Page& p : pages) {
            if (!p.live)
                continue;
            p.vb.Reset();
            p.revision = ++pageRevision;
        }
        generation++;
    }

    ChunkMeshStore::Backup ChunkMeshStore::Save() {
        std::vector<Gpu::BufferSource> sources;
        for (Page& p : pages) {
            if (!p.live)
                continue;
            sources.push_back({p.vb.Buffer(), p.vb.BarrierState(), p.vb.Bytes()});
            if (extBytes)
                sources.push_back({p.ext.Buffer(), p.ext.BarrierState(), p.ext.Bytes()});
        }
        Backup out;
        out.blobs = gpu->ReadBuffers(sources);
        return out;
    }

    void ChunkMeshStore::ReleaseGpu() {
        DiscardPrefetch(true);
        meshEpoch++;
        const auto drop = [&](Arena& a) {
            if (a.Buffer()) {
                gpu->ForgetBuffer(a.Buffer());
                gpu->Dev().destroy(a.Buffer());
            }
            a.Detach();
        };
        for (Page& p : pages) {
            if (!p.live)
                continue;
            drop(p.vb);
            if (extBytes)
                drop(p.ext);
        }
        drop(pattern);
        drop(localPattern);
        for (auto& [old, frames] : retiredPatterns) {
            gpu->ForgetBuffer(old.Buffer());
            old.Destroy(gpu->Dev());
        }
        retiredPatterns.clear();
    }

    bool ChunkMeshStore::Load(Backup&& backup) {
        meshEpoch++;
        size_t next = 0;
        bool ok = true;
        const auto restore = [&](Arena& a) {
            a.Detach();
            if (!a.Rebuild(gpu->Dev())) {
                ok = false;
                return;
            }
            if (next < backup.blobs.size() && !backup.blobs[next].empty())
                gpu->WriteBuffer(a, 0, backup.blobs[next].data(), backup.blobs[next].size());
            next++;
        };
        for (Page& p : pages) {
            if (!p.live)
                continue;
            restore(p.vb);
            if (extBytes)
                restore(p.ext);
        }
        if (patternQuads) {
            const uint32_t quads = patternQuads;
            pattern = Arena{};
            patternQuads = 0;
            ok = EnsurePattern(quads) && ok;
        }
        return ok;
    }

    bool ChunkMeshStore::BuildPage(conduit::device& dev, uint32_t vCap, uint32_t extBytes,
                                   uint32_t vertexStride, Page& p) {
        bool ok =
            p.vb.Create(dev, vCap, vertexStride,
                        conduit::buffer_usage::vertex | conduit::buffer_usage::storage, "chunk vertices");
        if (ok && extBytes)
            ok = p.ext.Create(dev, vCap, extBytes, conduit::buffer_usage::vertex, "chunk vertex extras");
        if (!ok)
            DestroyPage(dev, p);
        return ok;
    }

    void ChunkMeshStore::DestroyPage(conduit::device& dev, Page& p) {
        p.vb.Destroy(dev);
        p.ext.Destroy(dev);
    }

    int ChunkMeshStore::CreatePage(uint32_t minVerts, uint32_t stride) {
        frame::ProfileScope stage(frame::Profiler::TerrainPage);
        uint64_t block = std::clamp(gpu->Settings().terrainPageBytes, kMinBlockBytes, kBlockBytes);
        {
            conduit::device& dev = gpu->Dev();
            const conduit::adapter_info& adapter = gpu->Caps().adapter;
            if (adapter.type != conduit::adapter_type::discrete || adapter.dedicated_vram < (3ull << 30))
                block = std::min<uint64_t>(block, 64ull << 20);
            if (gpu->Api() == conduit::api::d3d12 && adapter.type == conduit::adapter_type::integrated)
                block = SharedTerrainPageBytes(block);
            const conduit::memory_budget budget = dev.query_memory_budget();
            if (budget.valid && budget.device_budget) {
                const uint64_t free = budget.device_budget > budget.device_usage
                                          ? budget.device_budget - budget.device_usage
                                          : 0;
                while (block > kMinBlockBytes && block * 3 > free)
                    block /= 2;
            }
        }
        Page p;
        for (;;) {
            const uint64_t perVertex = stride + extBytes;
            const uint32_t verts =
                static_cast<uint32_t>(std::min<uint64_t>(block / perVertex, 0x7ffffffcu)) & ~3u;
            const uint32_t vCap = std::max(verts, (minVerts + 3u) & ~3u);
            if (!extBytes && !memoryPressure && !trimFrames && Ready(nextVertices) &&
                uint64_t(vCap) * stride <= SharedTerrainPageBytes(kBlockBytes)) {
                p.vb = TakeArena(nextVertices);
                if (p.vb.Buffer()) {
                    p.vb.SetUnusedLayout(vCap, stride);
                    break;
                }
            }
            if (BuildPage(gpu->Dev(), vCap, extBytes, stride, p))
                break;
            if (block <= kMinBlockBytes)
                return -1;
            block /= 2;
        }
        gpu->MarkFreshBuffer(p.vb.Buffer());
        gpu->MarkFreshBuffer(p.ext.Buffer());
        p.live = true;
        if (PERLIN_ENV("PERLIN_STATS"))
            std::printf("[gpu] chunk block: %u vertices\n", p.vb.Capacity());
        for (size_t i = 0; i < pages.size(); i++)
            if (!pages[i].live) {
                pages[i] = std::move(p);
                return static_cast<int>(i);
            }
        pages.push_back(std::move(p));
        return static_cast<int>(pages.size()) - 1;
    }

    bool ChunkMeshStore::Alloc(uint32_t v, Chunk& out, uint32_t stride) {
        const auto tryPage = [&](Page& pg, int index) {
            if (!pg.live || pg.retiring || pg.vb.ElementBytes() != stride || pg.vb.LargestFree() < v)
                return false;
            uint32_t vo = 0;
            if (!pg.vb.Alloc(v, vo))
                return false;
            pg.emptyFrames = 0;
            pg.revision = ++pageRevision;
            out.page = index;
            out.vOff = vo;
            return true;
        };
        // Keep the usual fast first-fit path; during an explicit contraction
        // prefer occupied pages so newly built meshes do not keep empty arenas alive.
        if (!trimFrames) {
            for (size_t pi = 0; pi < pages.size(); pi++)
                if (tryPage(pages[pi], static_cast<int>(pi)))
                    return true;
        } else {
            size_t best = pages.size();
            uint32_t bestFit = UINT32_MAX;
            bool bestEmpty = true;
            for (size_t pi = 0; pi < pages.size(); ++pi) {
                auto& page = pages[pi];
                if (!page.live || page.retiring || page.vb.ElementBytes() != stride)
                    continue;
                const uint32_t fit = page.vb.BestFitSize(v);
                if (!fit)
                    continue;
                const bool empty = page.vb.Unused();
                if (best == pages.size() || (bestEmpty && !empty) || (bestEmpty == empty && fit < bestFit)) {
                    best = pi;
                    bestFit = fit;
                    bestEmpty = empty;
                }
            }
            if (best != pages.size() && tryPage(pages[best], static_cast<int>(best)))
                return true;
        }
        const int created = CreatePage(v, stride);
        if (created < 0 || !tryPage(pages[static_cast<size_t>(created)], created))
            return false;
        PrefetchTerrain();
        return true;
    }

    void ChunkMeshStore::RequestTrim() {
        // Called after an explicit distance contraction, before selection.
        // Leave live geometry untouched and clear only transient CPU caches.
        ClearSelections();
        caveGeneration = ~0ull;
        caveLastRun = -1e30;
        trimFrames = std::max(120u, gpu ? gpu->Frames() + 8u : 120u);
        trimCopyDelay = 0;
    }

    void ChunkMeshStore::RecordTrimCopies(conduit::command_list& list) {
        // Only after all terrain consumers in this frame have been recorded.
        // No new page, no CPU readback, no remesh, and at most 8 MiB of copies
        // per attempt. Extension streams cannot be relocated independently.
        if (!gpu || extBytes || pages.size() < 2 || PERLIN_ENV("PERLIN_NO_TERRAIN_EVACUATION") ||
            (gpu->Api() != conduit::api::vulkan && gpu->Api() != conduit::api::d3d12))
            return;
        // Ordinary streaming can leave sparse pages even without a distance
        // contraction. Amortize probes and cap routine copies more tightly.
        const bool explicitTrim = trimFrames != 0;
        if (!explicitTrim && (++residencyTick % (memoryPressure ? 60u : 120u)) != 0)
            return;
        if (!explicitTrim)
            trimCopyDelay = 0;
        if (trimCopyDelay) {
            --trimCopyDelay;
            return;
        }
        trimCopyDelay = explicitTrim ? 7u : 0u;
        const uint64_t budget = (explicitTrim ? 8ull : memoryPressure ? 4ull : 2ull) << 20;
        size_t source = pages.size();
        uint64_t smallest = budget + 1;
        // Only full-detail opaque columns participate in relocation. A distant
        // tile pins its own page, not every allocation in the terrain arena.
        std::vector<bool> pinned(pages.size(), false);
        const auto pin = [&](const Chunk& chunk) {
            if (chunk.page >= 0 && static_cast<size_t>(chunk.page) < pages.size())
                pinned[static_cast<size_t>(chunk.page)] = true;
        };
        for (const Candidate& c : blended)
            pin(*c.chunk);
        for (const auto& [key, tile] : lods)
            pin(tile);
        std::unordered_map<uint32_t, uint64_t> freeByStride;
        for (const auto& p : pages)
            if (p.live && !p.retiring && !p.vb.Unused())
                freeByStride[p.vb.ElementBytes()] += p.vb.FreeTotal();
        for (size_t i = pages.size(); i-- > 0;) {
            const auto& p = pages[i];
            if (!p.live || p.retiring || p.vb.Unused() || pinned[i])
                continue;
            const uint32_t live = p.vb.Capacity() - p.vb.FreeTotal();
            const uint64_t bytes = uint64_t{live} * p.vb.ElementBytes();
            if (live > p.vb.Capacity() / 4 || bytes > budget || bytes >= smallest)
                continue;
            const uint64_t free = freeByStride[p.vb.ElementBytes()] - p.vb.FreeTotal();
            if (free >= live) {
                source = i;
                smallest = bytes;
            }
        }
        if (source == pages.size())
            return;
        Page& old = pages[source];
        const uint32_t stride = old.vb.ElementBytes();
        std::vector<Chunk*> live;
        uint64_t total = 0;
        for (auto& [key, g] : chunks) {
            if (g.page != static_cast<int>(source))
                continue;
            // Do not alter translucent draw ordering or sort cache locations.
            if (g.sort)
                return;
            live.push_back(&g);
            total += g.vCount;
        }
        if (live.empty() || total != old.vb.Capacity() - old.vb.FreeTotal())
            return;
        std::sort(live.begin(), live.end(), [](const Chunk* a, const Chunk* b) {
            return a->vCount != b->vCount ? a->vCount > b->vCount : a->vOff < b->vOff;
        });
        std::vector<ArenaAllocation> allocations;
        allocations.reserve(live.size());
        for (const Chunk* g : live)
            allocations.push_back({g->vOff, g->vCount});
        std::vector<size_t> destinations;
        for (size_t j = 0; j < pages.size(); ++j) {
            const auto& q = pages[j];
            if (j != source && q.live && !q.retiring && !q.vb.Unused() && q.vb.ElementBytes() == stride)
                destinations.push_back(j);
        }
        std::vector<ArenaMove> moves;
        moves.reserve(live.size());
        const auto release = [&](size_t page, uint32_t off, uint32_t n) {
            pages[page].vb.Free(off, n);
        };
        if (!PlanArenaEvacuation(
                allocations, destinations, patternQuads * 4, moves,
                [&](size_t page, uint32_t n) {
                    return pages[page].vb.BestFitSize(n);
                },
                [&](size_t page, uint32_t n, uint32_t& off) {
                    return pages[page].vb.Alloc(n, off);
                },
                release))
            return;
        std::vector<Gpu::ArenaCopy> copies;
        copies.reserve(moves.size());
        for (const auto& m : moves)
            copies.push_back({pages[m.page].vb.Buffer(), uint64_t{m.to} * stride, uint64_t{m.from} * stride,
                              uint64_t{m.count} * stride});
        if (!gpu->RecordArenaCopies(list, old.vb.Buffer(), copies)) {
            for (const auto& m : moves)
                release(m.page, m.to, m.count);
            return;
        }
        // The queued copies execute after the old draws and before subsequent
        // frames. Publish new indices only after all recording has succeeded.
        for (size_t i = 0; i < moves.size(); ++i) {
            const auto& m = moves[i];
            Chunk& g = *live[i];
            for (auto& offset : g.iOff)
                offset = RelocatedIndex(offset, m.from, m.to);
            g.vOff = m.to;
            g.page = static_cast<int>(m.page);
            pages[m.page].emptyFrames = 0;
            pages[m.page].revision = ++pageRevision;
            old.vb.Free(m.from, m.count);
            Note(Key(g.cx, g.cz), false);
        }
        // Keep the old handle alive across in-flight frames; never refill it.
        old.retiring = true;
        old.revision = ++pageRevision;
        old.emptyFrames = 0;
        ++meshEpoch;
        if (PERLIN_ENV("PERLIN_STATS"))
            std::printf("[gpu] evacuated terrain page %zu: %llu copied / %llu reclaimed bytes\n", source,
                        static_cast<unsigned long long>(smallest),
                        static_cast<unsigned long long>(old.vb.Bytes()));
    }

    void ChunkMeshStore::ReleaseEmptyPages() {
        for (size_t i = 0; i < retiredPatterns.size();) {
            if (++retiredPatterns[i].second < static_cast<int>(std::max(8u, gpu->Frames() + 2u))) {
                i++;
                continue;
            }
            gpu->ForgetBuffer(retiredPatterns[i].first.Buffer());
            retiredPatterns[i].first.Destroy(gpu->Dev());
            retiredPatterns.erase(retiredPatterns.begin() + static_cast<std::ptrdiff_t>(i));
        }
        const bool trimming = trimFrames != 0;
        if (trimFrames)
            --trimFrames;
        if ((memoryProbeTick++ % 120u) == 0 &&
            (gpu->Api() == conduit::api::vulkan || gpu->Api() == conduit::api::d3d12)) {
            const auto b = gpu->Dev().query_memory_budget();
            memoryPressure = TerrainMemoryPressure(memoryPressure, b.valid, b.device_budget, b.device_usage);
        }
        if (trimming || memoryPressure)
            DiscardPrefetch(false);
        if (pattern.Buffer() && Ready(nextIndices)) {
            auto unused = TakeArena(nextIndices);
            if (unused.Buffer())
                unused.Destroy(gpu->Dev());
        }
        const int idleFrames = static_cast<int>(TerrainIdleFrames(trimming, memoryPressure, gpu->Frames()));
        // Retain one spare shared-memory page through short streaming gaps.
        // Explicit trims and budget pressure always take precedence.
        bool keepSpare = !nextVertices.valid() && !pages.empty() && !trimming && !memoryPressure &&
                         gpu->Api() == conduit::api::d3d12 &&
                         gpu->Caps().adapter.type == conduit::adapter_type::integrated;
        size_t liveCount = 0;
        for (const Page& p : pages)
            liveCount += p.live ? 1 : 0;
        for (Page& p : pages) {
            if (!p.live)
                continue;
            if (keepSpare && !p.retiring && p.vb.Unused() &&
                uint64_t(p.vb.Capacity()) * (p.vb.ElementBytes() + extBytes) <=
                    SharedTerrainPageBytes(kBlockBytes)) {
                keepSpare = false;
                p.emptyFrames = 0;
                continue;
            }
            if (!TerrainPageReclaimable(p.vb.Unused(), liveCount, trimming, memoryPressure, p.retiring)) {
                p.emptyFrames = 0;
                continue;
            }
            if (++p.emptyFrames <
                (p.retiring ? static_cast<int>(std::max(8u, gpu->Frames() + 2u)) : idleFrames))
                continue;
            gpu->ForgetBuffer(p.vb.Buffer());
            gpu->ForgetBuffer(p.ext.Buffer());
            p.vb.Destroy(gpu->Dev());
            p.ext.Destroy(gpu->Dev());
            p.live = false;
            liveCount--;
            meshEpoch++;
        }
        // Page IDs of live allocations remain unchanged.
        while (!pages.empty() && !pages.back().live)
            pages.pop_back();
    }

    void ChunkMeshStore::IndexChunk(Chunk& chunk) {
        const Candidate c{&chunk, chunk.cx, chunk.cz, chunk.minY, chunk.maxY};
        chunk.cullIndex = candidates.size();
        candidates.push_back(c);
        if (chunk.layerCount[static_cast<size_t>(RenderLayer::Translucent)] ||
            chunk.layerCount[static_cast<size_t>(RenderLayer::TranslucentCull)]) {
            chunk.blendIndex = blended.size();
            blended.push_back(c);
        }
    }

    void ChunkMeshStore::UnindexChunk(Chunk& chunk) {
        const auto remove = [&](std::vector<Candidate>& list, size_t Chunk::* field) {
            size_t& slot = chunk.*field;
            if (slot == SIZE_MAX)
                return;
            list[slot] = list.back();
            list[slot].chunk->*field = slot;
            list.pop_back();
            slot = SIZE_MAX;
        };
        remove(candidates, &Chunk::cullIndex);
        remove(blended, &Chunk::blendIndex);
    }

    void ChunkMeshStore::Free(Chunk& c) {
        if (c.page >= 0 && c.page < static_cast<int>(pages.size()) &&
            pages[static_cast<size_t>(c.page)].live) {
            Page& pg = pages[static_cast<size_t>(c.page)];
            pg.vb.Free(c.vOff, c.vCount);
            pg.revision = ++pageRevision;
        }
        c.page = -1;
    }

    void ChunkMeshStore::Update(bool lod, int cx, int cz, int size, const Tessellator& tess,
                                uint64_t version) {
        Upload(lod ? lods : chunks, Key(cx, cz), lod, cx, cz, size, tess, version);
    }

    void ChunkMeshStore::UpdateDistantTile(int x, int z, int widthChunks, const Tessellator& tess,
                                           uint64_t version) {
        // Adjacent levels can have the same tile indices. Key by the origin in chunks,
        // while the cullers expect coordinates expressed in multiples of the tile size.
        Upload(lods, Key(x, z), true, x / widthChunks, z / widthChunks, widthChunks * 16, tess, version);
    }

    void ChunkMeshStore::Remove(bool lod, int cx, int cz) {
        auto& target = lod ? lods : chunks;
        const auto it = target.find(Key(cx, cz));
        if (it == target.end())
            return;
        meshEpoch++;
        Note(Key(cx, cz), lod);
        EraseMesh(target, it, lod);
        if (!lod)
            generation++;
    }

    void ChunkMeshStore::Recalc(LodGroup& g) {
        bool first = true;
        for (const Chunk* m : g.members) {
            const float s = static_cast<float>(m->size);
            const float x0 = m->cx * s, z0 = m->cz * s;
            if (first) {
                g.x0 = x0;
                g.z0 = z0;
                g.x1 = x0 + s;
                g.z1 = z0 + s;
                g.minY = m->minY;
                g.maxY = m->maxY;
                first = false;
            } else {
                g.x0 = std::min(g.x0, x0);
                g.z0 = std::min(g.z0, z0);
                g.x1 = std::max(g.x1, x0 + s);
                g.z1 = std::max(g.z1, z0 + s);
                g.minY = std::min(g.minY, m->minY);
                g.maxY = std::max(g.maxY, m->maxY);
            }
        }
    }

    void ChunkMeshStore::LodAdd(const Chunk& chunk) {
        LodGroup& g = lodGroups[Key(chunk.cx >> 3, chunk.cz >> 3)];
        g.members.push_back(&chunk);
        Recalc(g);
    }

    void ChunkMeshStore::LodDrop(const Chunk& chunk) {
        const auto it = lodGroups.find(Key(chunk.cx >> 3, chunk.cz >> 3));
        if (it == lodGroups.end())
            return;
        auto& members = it->second.members;
        const auto at = std::ranges::find(members, &chunk);
        if (at != members.end()) {
            *at = members.back();
            members.pop_back();
        }
        if (members.empty())
            lodGroups.erase(it);
        else
            Recalc(it->second);
    }

}
