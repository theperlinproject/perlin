#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/chunk/DirtyMeshColumns.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include <algorithm>
#include <chrono>

namespace perlin {
    void LevelRenderer::ResetAll(Level& level) {
        generation++;
        gpuMeshRadius = std::numeric_limits<int>::max();
        meshUploadRetryAt = {};
        DropReuse(nullptr);
        DiscardMeshes();
        pendingUploads.clear();
        info.clear();
        specials.clear();
        shown.clear();
        meshKey.clear();
        wantKey.clear();
        inFlight.clear();
        demandView = {};
        streamingPacer.Reset();
        dirtyDeferred = false;
        farPositions.clear();
        evictionPending = true;
        queue.clear();
        queueHead = 0;
        queueForce = true;
        remeshOutstanding.clear();
        localEdits.clear();
        level.MarkAllDirty();
    }

    void LevelRenderer::RemeshWaiting() {
        const auto chunks = ServerBlocks::Instance().TakeWaitingChunks();
        if (chunks.empty())
            return;
        MesherInvalidateCaches();
        PosSet targets;

        for (const auto& [cx, cz] : chunks)
            for (int dz = -1; dz <= 1; dz++)
                for (int dx = -1; dx <= 1; dx++)
                    targets.insert(ChunkPos{cx + dx, cz + dz});
        for (const auto& [pos, cancelled] : inFlight)
            targets.insert(pos);
        for (const ChunkPos& pos : targets) {

            if (meshKey.erase(pos))
                remeshOutstanding.insert(pos);
            Recompute(pos);
        }
    }

    bool LevelRenderer::AssetsBusy() const {
        return (uploadedTiles > 0 && !atlasUploaded) || assetsStale || assetJob.valid() ||
               serverPackReloadPending || BlockLibrary::CustomBuildTotal() > 0;
    }

    LevelRenderer::LoadStatus LevelRenderer::AssetStatus() const {
        LoadStatus s;
        const int total = BlockLibrary::CustomBuildTotal();
        if (total > 0) {
            const int done = std::min(BlockLibrary::CustomBuildDone(), total);
            s.message = "Building the server's custom blocks";
            s.detail = std::to_string(done) + " / " + std::to_string(total);
            s.progress = static_cast<float>(done) / static_cast<float>(total);
        } else if (serverPackReloadPending) {
            s.message = "Loading the server's resource packs";
        } else if (assetJob.valid() || assetsStale) {
            s.message = "Preparing block textures and models";
        } else if (!atlasUploaded) {
            s.message = "Uploading textures";
            if (blocks->TilesLoaded() > 0)
                s.progress = static_cast<float>(uploadedTiles) / blocks->TilesLoaded();
        }
        return s;
    }

    bool LevelRenderer::ServerBlocksSettled() {
        if (ServerBlocks::Instance().Pending() || ServerBlocks::Instance().HasWaiting())
            return false;
        for (auto it = remeshOutstanding.begin(); it != remeshOutstanding.end();) {
            if (inFlight.contains(*it) || wantKey.contains(*it))
                ++it;
            else
                it = remeshOutstanding.erase(it);
        }
        return remeshOutstanding.empty();
    }

    bool LevelRenderer::UnderCamera(const ChunkPos& pos) const {
        constexpr float reach = 8.5f;
        return std::abs(static_cast<float>(pos.x) * 16.0f + 8.0f - viewX) <= reach &&
               std::abs(static_cast<float>(pos.z) * 16.0f + 8.0f - viewZ) <= reach;
    }

    void LevelRenderer::Recompute(const ChunkPos& pos) {
        const auto self = info.find(pos);
        if (self == info.end() || !demandView.Contains(pos.x, pos.z)) {
            wantKey.erase(pos);
            return;
        }
        MeshRequest request;
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                if (dx == 0 && dz == 0)
                    request.Include(self->second.version + 1);
                else if (const auto n = info.find(ChunkPos{pos.x + dx, pos.z + dz}); n != info.end())
                    request.Neighbor(n->second.borderVersion, n->second.streaming, n->second.firstSeen);
                else
                    request.Missing(self->second.readyAt);
            }
        request.Finish(self->second.streaming, self->second.firstSeen);
        // A load ends when the columns under the camera are drawn. Mesh those with the neighbours that
        // have arrived; the others rebuild them later as usual.
        const bool awaited = fastBuild && !self->second.streaming && UnderCamera(pos) && !shown.contains(pos);
        if (awaited || localEdits.contains(pos))
            request.earliest = 0;
        const auto built = meshKey.find(pos);
        if (built != meshKey.end() && built->second == request.key) {
            wantKey.erase(pos);
            if (!inFlight.contains(pos))
                localEdits.erase(pos);
        } else {
            const auto [it, added] = wantKey.try_emplace(pos, request);
            if (!added && it->second.key == request.key && it->second.earliest == request.earliest)
                return;
            if (!added)
                it->second = request;
            if (!inFlight.contains(pos))
                queueForce = true;
        }
    }

    bool LevelRenderer::BesidePlayer(const ChunkPos& pos) const {
        return localEdits.contains(pos) || (std::abs(pos.x - viewChunkX) <= 1 &&
                                            std::abs(pos.z - viewChunkZ) <= 1 && shown.contains(pos));
    }

    bool LevelRenderer::RebuildColumn(const ChunkPos& pos) {
        if (!info.contains(pos) || !demandView.Contains(pos.x, pos.z))
            return false;
        meshKey.erase(pos);
        Recompute(pos);
        return wantKey.contains(pos);
    }

    void LevelRenderer::ApplyDirty(Level& level) {
        drained.clear();
        // A queued writer may hold up every new reader. Retry after uploads
        // instead of switching to a blocking read after a run of busy frames.
        const bool unattended = pace != BuildPace::Smooth;
        const size_t limit = unattended ? 4096 : RemainingMs() < 0.5 ? 32 : 96;
        drained.reserve(limit);
        dirtyDeferred = !level.DrainDirty(drained, unattended, limit);
        if (dirtyDeferred)
            return;
        if (drained.empty())
            return;
        touchedPositions.clear();
        static thread_local DirtyMeshColumns dirtyColumns;
        const bool dense =
            drained.size() >= 32 && dirtyColumns.Reset(demandView.x, demandView.z, demandView.radius);
        if (!dense) {
            const size_t width = static_cast<size_t>(2 * std::max(demandView.radius, 0) + 7);
            touchedPositions.reserve(std::min(drained.size(), width * width) * 9);
        }
        for (const DirtyChunk& d : drained) {
            if (d.exists) {
                // Discard work started before the edit. Let subsequent rebuilds
                // reach the screen even if edits continue faster than meshing.
                if (d.localEdit && demandView.Contains(d.pos.x, d.pos.z) && localEdits.insert(d.pos).second &&
                    inFlight.contains(d.pos))
                    meshKey.erase(d.pos);
                auto [it, added] = info.try_emplace(d.pos);
                auto& old = it->second;
                if (!added && !d.localEdit && old.version == d.version &&
                    old.borderVersion == d.borderVersion && old.streaming == d.streaming &&
                    old.firstSeen == d.firstSeen && old.readyAt == d.readyAt)
                    continue;
                // A column depends only on its neighbors' border versions and
                // streaming state. Interior edits invalidate its own mesh alone,
                // until lighting reports that they changed the border's light.
                const bool interior = !added && old.borderVersion == d.borderVersion &&
                                      old.streaming == d.streaming && old.firstSeen == d.firstSeen;
                old = {d.version, d.borderVersion, d.streaming, d.firstSeen, d.readyAt};
                if (interior) {
                    if (demandView.Contains(d.pos.x, d.pos.z)) {
                        if (dense)
                            dirtyColumns.Add(d.pos.x, d.pos.z);
                        else
                            touchedPositions.push_back(d.pos);
                    }
                    continue;
                }
            } else {
                localEdits.erase(d.pos);
                info.erase(d.pos);
                specials.erase(d.pos);
                meshKey.erase(d.pos);
                // keepVisible invalidation deliberately clears meshKey, not shown.
                if (shown.contains(d.pos))
                    context.RemoveChunkMesh(d.pos.x, d.pos.z);
                if (const auto job = inFlight.find(d.pos); job != inFlight.end())
                    job->second->store(true, std::memory_order_relaxed);
                DropReuse(&d.pos);
                wantKey.erase(d.pos);
                shown.erase(d.pos);
            }
            if (!demandView.NearBoundary(d.pos.x, d.pos.z))
                continue;
            if (dense) {
                dirtyColumns.AddNeighborhood(d.pos.x, d.pos.z);
            } else {
                VisitDirtyNeighbors(d.pos.x, d.pos.z, [&](int x, int z) {
                    touchedPositions.push_back({x, z});
                });
            }
        }
        if (dense) {
            dirtyColumns.VisitColumns([&](int x, int z) {
                Recompute({x, z});
            });
            return;
        }
        // Batch dirty notifications in reusable contiguous storage. No node
        // allocation per neighbour, and every column is recomputed once.
        std::sort(touchedPositions.begin(), touchedPositions.end(), [](const ChunkPos& a, const ChunkPos& b) {
            return a.x != b.x ? a.x < b.x : a.z < b.z;
        });
        touchedPositions.erase(std::unique(touchedPositions.begin(), touchedPositions.end()),
                               touchedPositions.end());
        for (const ChunkPos& pos : touchedPositions)
            Recompute(pos);
    }

    void LevelRenderer::RefreshMeshDemand() {
        const MeshDemandView next{viewChunkX, viewChunkZ, EffectiveDistance()};
        if (next == demandView)
            return;
        const MeshDemandView previous = demandView;
        demandView = next;
        evictionPending = true;
        // Retained network columns are not pending mesh work. A one-column
        // camera movement only visits the newly admitted row spans.
        std::erase_if(localEdits, [&](const ChunkPos& pos) {
            return !next.Contains(pos.x, pos.z);
        });
        std::erase_if(wantKey, [&](const auto& e) {
            return !next.Contains(e.first.x, e.first.z);
        });
        if (!info.empty()) {
            const size_t width = static_cast<size_t>(2 * next.radius + 3);
            if (info.size() < width) {
                for (const auto& [pos, ignored] : info)
                    if (next.Contains(pos.x, pos.z) && !previous.Contains(pos.x, pos.z))
                        Recompute(pos);
            } else
                next.VisitEntering(previous, [&](int x, int z) {
                    Recompute({x, z});
                });
        }
        queueForce = true;
        if (previous.radius > next.radius) {
            for (const auto& [pos, cancelled] : inFlight) {
                if (!next.Contains(pos.x, pos.z)) {
                    cancelled->store(true, std::memory_order_relaxed);
                    meshKey.erase(pos);
                }
            }
            queue.clear();
            queueHead = 0;
            EvictFarMeshes(true);
            // A large RD session can leave tens of thousands of now-empty
            // hash buckets and queue slots. Reclaim only substantial excess on
            // contractions; don't rehash during ordinary camera movement.
            const auto trimMap = [](auto& map) {
                if (map.bucket_count() > std::max<size_t>(4096, map.size() * 4))
                    map.rehash(0);
            };
            trimMap(wantKey);
            trimMap(meshKey);
            trimMap(shown);
            trimMap(specials);
            trimMap(remeshOutstanding);
            if (queue.capacity() > std::max<size_t>(4096, wantKey.size() * 4))
                decltype(queue)().swap(queue);
            farPositions.clear();
            if (farPositions.capacity() > std::max<size_t>(4096, shown.size() * 4))
                decltype(farPositions)().swap(farPositions);
            DropReuse(nullptr);
            meshObjects->ClearIdle();
            context.TrimChunkCaches();
        }
    }

    void LevelRenderer::EvictFarMeshes(bool force) {
        // A teleport can strand thousands of meshes. Collect once, then
        // distribute removals across frames. Explicit RD reductions still
        // drain immediately before trimming the arena.
        if (force || farPositions.empty()) {
            if (!force && !evictionPending)
                return;
            const auto now = std::chrono::steady_clock::now();
            if (!force && now - lastEvict < std::chrono::milliseconds(750))
                return;
            lastEvict = now;
            evictionPending = false;
            farPositions.clear();
            for (const ChunkPos& pos : shown)
                if (!demandView.Retain(pos.x, pos.z))
                    farPositions.push_back(pos);
            for (const auto& [pos, key] : meshKey)
                if (!demandView.Retain(pos.x, pos.z) && !shown.contains(pos))
                    farPositions.push_back(pos);
        }
        size_t examined = 0;
        while (!farPositions.empty()) {
            if (!force && (examined >= 64 || (examined && examined % 8 == 0 && RemainingMs() <= 0)))
                break;
            ++examined;
            const ChunkPos pos = farPositions.back();
            farPositions.pop_back();
            // The camera may have returned while an eviction was queued.
            if (demandView.Retain(pos.x, pos.z))
                continue;
            if (const auto job = inFlight.find(pos); job != inFlight.end())
                job->second->store(true, std::memory_order_relaxed);
            meshKey.erase(pos);
            specials.erase(pos);
            if (shown.erase(pos))
                context.RemoveChunkMesh(pos.x, pos.z);
            wantKey.erase(pos);
            remeshOutstanding.erase(pos);
            DropReuse(&pos);
        }
        // Every removed position was outside demand. Existing priorities
        // remain valid and Schedule already checks each pending key again.
    }
}
