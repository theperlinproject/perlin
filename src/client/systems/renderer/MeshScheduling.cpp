#include "client/systems/renderer/chunk/DirtyMeshColumns.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include <cstdio>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/ThreadPool.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/Platform.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "util/PerformancePolicy.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
#include "client/systems/resources/BedrockSamples.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/ui/Crosshair.hpp"
#include <iostream>
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "util/Paths.hpp"
#include "world/level/lighting/LightRegistry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>
#include "util/Log.hpp"

namespace perlin {
    void LevelRenderer::UploadFinishedMeshes() {
        // Only transfer newly completed results, never shift the entire deferred
        // queue back into the worker queue every frame.
        {
            std::lock_guard lock(doneMutex);
            if (!done.empty())
                drainedDone.swap(done);
        }
        for (auto& result : drainedDone)
            pendingUploads.push_back(std::move(result));
        drainedDone.clear();
        const uint32_t current = generation.load();
        const auto uploadStart = std::chrono::steady_clock::now();
        size_t uploaded = 0;
        uint64_t bytes = 0;
        size_t examined = 0;
        const uint64_t byteBudget = std::max<uint64_t>(
            1ull << 20, static_cast<uint64_t>(static_cast<double>(uploadBytes) * streamingPacer.Scale()));
        while (!pendingUploads.empty()) {
            if (examined++ && (examined % 16 == 0) && RemainingMs() <= 0)
                break;
            MeshResult& r = pendingUploads.front();
            // Never remove a replacement job's in-flight marker when an old
            // world/asset generation completes late.
            if (r.generation != current) {
                pendingUploads.pop_front();
                continue;
            }
            const auto key = meshKey.find(r.pos);
            if (!r.mesh || key == meshKey.end() || key->second != r.key ||
                !demandView.Retain(r.pos.x, r.pos.z)) {
                inFlight.erase(r.pos);
                if (key != meshKey.end() && key->second == r.key)
                    meshKey.erase(key);
                DropReuse(&r.pos);
                Recompute(r.pos);
                pendingUploads.pop_front();
                continue;
            }
            uint64_t meshBytes = r.mesh->Vertices().size() * sizeof(Vertex) + r.mesh->packVertices.size();
            for (int layer = 0; layer < kRenderLayerCount; ++layer)
                meshBytes += r.mesh->Indices(static_cast<RenderLayer>(layer)).size() * sizeof(uint32_t);
            if (!CanUploadMesh(bytes, meshBytes, byteBudget, uploaded) ||
                (uploaded && (RemainingMs() <= 0 || std::chrono::duration<double, std::milli>(
                                                        std::chrono::steady_clock::now() - uploadStart)
                                                            .count() >= uploadBudgetMs)))
                break;
            inFlight.erase(r.pos);
            const auto u0 = std::chrono::steady_clock::now();
            context.UpdateChunkMesh(r.pos.x, r.pos.z, *r.mesh, r.key);
            shown.insert(r.pos);
            loadProfile.uploaded++;
            loadProfile.uploadMs +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - u0).count();
            if (r.mesh->Specials().empty())
                specials.erase(r.pos);
            else
                specials[r.pos] = r.mesh->Specials();
            bytes += meshBytes;
            ++uploaded;
            pendingUploads.pop_front();
        }
        if (uploaded)
            uploadedLastFrame = true;
    }

    void LevelRenderer::ResetAll(Level& level) {
        generation++;
        DropReuse(nullptr);
        {
            std::lock_guard lock(doneMutex);
            done.clear();
        }
        pendingUploads.clear();
        info.clear();
        specials.clear();
        shown.clear();
        meshKey.clear();
        wantKey.clear();
        inFlight.clear();
        demandView = {};
        queue.clear();
        queueHead = 0;
        queueForce = true;
        remeshOutstanding.clear();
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
        return assetsStale || assetJob.valid() || serverPackReloadPending ||
               BlockLibrary::CustomBuildTotal() > 0;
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

    void LevelRenderer::Recompute(const ChunkPos& pos) {
        const auto self = info.find(pos);
        if (self == info.end() || !demandView.Contains(pos.x, pos.z)) {
            wantKey.erase(pos);
            return;
        }
        uint64_t key = 1469598103934665603ull;
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                uint64_t version = 0;
                if (dx == 0 && dz == 0) {
                    version = self->second.version + 1;
                } else if (const auto n = info.find(ChunkPos{pos.x + dx, pos.z + dz}); n != info.end()) {
                    version = n->second.borderVersion + 1;
                }
                key = (key ^ version) * 1099511628211ull;
            }
        const auto built = meshKey.find(pos);
        if (built != meshKey.end() && built->second == key)
            wantKey.erase(pos);
        else {
            wantKey[pos] = key;
            queueForce = true;
        }
    }

    void LevelRenderer::ApplyDirty(Level& level) {
        drained.clear();
        level.DrainDirty(drained);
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
                info[d.pos] = {d.version, d.borderVersion, d.streaming, d.firstSeen, d.readyAt};
            } else {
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

    bool LevelRenderer::Ready(const ChunkPos& pos, uint64_t now) const {
        const ChunkInfo& self = info.at(pos);
        if (self.streaming)
            return now - self.firstSeen > 3000;
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                if (!dx && !dz)
                    continue;
                const auto n = info.find(ChunkPos{pos.x + dx, pos.z + dz});
                if (n == info.end()) {
                    if (now - self.readyAt < 80)
                        return false;
                } else if (n->second.streaming && now - n->second.firstSeen < 400) {
                    return false;
                }
            }
        return true;
    }

    void LevelRenderer::RefreshMeshDemand() {
        const MeshDemandView next{viewChunkX, viewChunkZ, EffectiveDistance()};
        if (next == demandView)
            return;
        const MeshDemandView previous = demandView;
        demandView = next;
        // Retained network columns are not pending mesh work. A one-column
        // camera movement only visits the newly admitted row spans.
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
        const auto now = std::chrono::steady_clock::now();
        if (!force && now - lastEvict < std::chrono::milliseconds(750))
            return;
        lastEvict = now;
        farPositions.clear();
        // The GPU may still contain a visible old mesh during an asset rebuild.
        for (const ChunkPos& pos : shown)
            if (!demandView.Retain(pos.x, pos.z))
                farPositions.push_back(pos);
        for (const auto& [pos, key] : meshKey)
            if (!shown.contains(pos) && !demandView.Retain(pos.x, pos.z))
                farPositions.push_back(pos);
        for (const ChunkPos& pos : farPositions) {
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
        if (!farPositions.empty())
            queueForce = true;
    }

    void LevelRenderer::RebuildQueue(float camX, float camZ, const Frustum& frustum) {
        const auto t0 = std::chrono::steady_clock::now();
        const uint64_t now = Level::NowMs();
        queue.clear();
        queueHead = 0;
        const int meshRadius = EffectiveDistance();
        queueRadius = meshRadius;
        const int camChunkX = static_cast<int>(std::floor(camX / 16.0f)),
                  camChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        queueCamX = camChunkX;
        queueCamZ = camChunkZ;
        for (const auto& [pos, key] : wantKey) {
            // Keep the same one-column prefetch ring Java uses for tracking.
            if (!InJavaViewDistance(camChunkX, camChunkZ, pos.x, pos.z, meshRadius, 2))
                continue;
            if (inFlight.contains(pos))
                continue;
            if (!Ready(pos, now))
                continue;
            const float dx = pos.x * 16.0f + 8.0f - camX;
            const float dz = pos.z * 16.0f + 8.0f - camZ;
            const float d = dx * dx + dz * dz;
            const float x0 = pos.x * 16.0f, z0 = pos.z * 16.0f;
            const bool visible =
                frustum.Visible(x0, static_cast<float>(Chunk::MIN_Y), z0, x0 + 16.0f,
                                static_cast<float>(Chunk::MIN_Y + Chunk::HEIGHT), z0 + 16.0f);
            queue.push_back({visible ? d : d + 1e9f, d, pos, key});
        }
        // Select the best ready jobs only after visibility/ready filtering.
        // Sorting thousands of entries that cannot be submitted this frame
        // wastes CPU and can push visible chunks out of the retained window.
        const size_t queueLimit = std::max<size_t>(128, maxInFlight * 16);
        SelectMeshQueue(queue, queueLimit, [](const Pending& a, const Pending& b) {
            return a.distance < b.distance;
        });
        queueBuilt = t0;
        queueForce = false;
        loadProfile.rebuilds++;
        loadProfile.rebuildMs +=
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }

    void LevelRenderer::Schedule(Level& level, float camX, float camZ, const Frustum& frustum) {
        if (wantKey.empty() || !AssetsCurrent()) {
            queue.clear();
            queueHead = 0;
            return;
        }
        const bool async = atlasUploaded && blocks->Complete() && biomeTints->Ready();
        size_t freeSlots = async ? (maxInFlight > inFlight.size() ? maxInFlight - inFlight.size() : 0) : 64;
        bool urgentOnly = false;
        if (!freeSlots && async) {
            if ((++urgentTick & 3) != 0)
                return;
            const size_t urgentLimit = maxInFlight + 3;
            if (inFlight.size() >= urgentLimit)
                return;
            freeSlots = urgentLimit - inFlight.size();
            urgentOnly = true;
        }

        const auto tnow = std::chrono::steady_clock::now();
        const double sinceBuild = std::chrono::duration<double, std::milli>(tnow - queueBuilt).count();
        const bool drained = queueHead >= queue.size();
        const int camChunkX = static_cast<int>(std::floor(camX / 16.0f)),
                  camChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        const bool moved = camChunkX != queueCamX || camChunkZ != queueCamZ;
        const bool smallQueue = wantKey.size() < 4096;
        if (queueRadius != EffectiveDistance() || (queueForce && (smallQueue || sinceBuild > 40.0)) ||
            (drained && sinceBuild > (smallQueue ? 0.0 : 25.0)) ||
            (moved && sinceBuild > (smallQueue ? 0.0 : 120.0)) || sinceBuild > (smallQueue ? 60.0 : 250.0))
            RebuildQueue(camX, camZ, frustum);
        if (queueHead >= queue.size())
            return;

        if (!async) {
            const auto waitNow = std::chrono::steady_clock::now();
            if (firstWaitAt.time_since_epoch().count() == 0)
                firstWaitAt = waitNow;
            if (waitNow - firstWaitAt < std::chrono::seconds(20))
                return;
            const auto start = std::chrono::steady_clock::now();
            size_t taken = 0;
            while (queueHead < queue.size() && taken < freeSlots) {
                if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(6))
                    break;
                const Pending job = queue[queueHead++];
                const auto w = wantKey.find(job.pos);
                if (w == wantKey.end() || w->second != job.key || !demandView.Contains(job.pos.x, job.pos.z))
                    continue;
                taken++;
                meshKey[job.pos] = job.key;
                wantKey.erase(job.pos);
                Tessellator mesh;
                mesh.Begin();
                BuildChunkMesh(level, job.pos, mesh, blocks.get(), biomeTints.get(), nullptr,
                               terrainLighting);
                mesh.End();
                context.UpdateChunkMesh(job.pos.x, job.pos.z, mesh, job.key);
                shown.insert(job.pos);
            }
            return;
        }

        freeSlots = std::min(freeSlots, meshPool->Available());
        size_t admitted = 0;
        // Publish a few jobs at a time: workers can start immediately while
        // the render thread prepares the next group of snapshots.
        std::array<ThreadPool::Job, 4> batch{};
        size_t batchCount = 0;
        const auto submit = [&] {
            meshPool->SubmitBatch(std::span(batch).first(batchCount));
            batchCount = 0;
        };
        while (freeSlots > 0 && queueHead < queue.size()) {
            if (admitted && RemainingMs() <= 0)
                break;
            const Pending job = queue[queueHead];
            if (urgentOnly && job.raw > 1600.0f) {
                break;
            }
            queueHead++;
            const auto w = wantKey.find(job.pos);
            if (w == wantKey.end() || w->second != job.key || inFlight.contains(job.pos) ||
                !demandView.Contains(job.pos.x, job.pos.z))
                continue;
            freeSlots--;
            ++admitted;
            const bool remesh = meshKey.contains(job.pos);
            meshKey[job.pos] = job.key;
            wantKey.erase(w);
            auto cancelled = std::make_shared<std::atomic_bool>(false);
            inFlight.emplace(job.pos, cancelled);
            loadProfile.submitted++;

            const uint32_t gen = generation.load();
            Level* target = &level;

            batch[batchCount++] = {
                [this, target, job, gen, remesh, cancelled, lib = blocks, tints = biomeTints,
                 lighting = terrainLighting] {
                    const auto obsolete = [&] {
                        return stopping || generation.load() != gen;
                    };
                    const auto cancel = [&] {
                        if (obsolete())
                            return true;
                        if (!cancelled->load(std::memory_order_relaxed))
                            return false;
                        std::lock_guard lock(doneMutex);
                        if (!obsolete())
                            done.push_back({job.pos, job.key, gen, {}});
                        return true;
                    };
                    if (cancel())
                        return;
                    auto mesh = meshObjects->Acquire();
                    std::shared_ptr<MeshReuse> reuse = remesh && reuseColumns ? TakeReuse(job.pos) : nullptr;
                    if (reuse)
                        reuse->generation = gen;
                    const auto t0 = std::chrono::steady_clock::now();
                    mesh->Begin();
                    BuildChunkMesh(*target, job.pos, *mesh, lib.get(), tints.get(), reuse.get(), lighting);
                    if (cancel())
                        return;
                    mesh->End(true);
                    mesh->ComputeBounds();
                    context.PrepareChunkMesh(*mesh);
                    if (cancel())
                        return;
                    if (reuse && generation.load() == gen) {
                        reuse->mesh = mesh;
                        KeepReuse(job.pos, std::move(reuse));
                    }
                    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                        std::chrono::steady_clock::now() - t0)
                                        .count();
                    const long long ms = us / 1000;
                    probeJobs++;
                    probeJobUs += static_cast<uint64_t>(us);
                    if (remesh)
                        probeRemesh++;
                    if (ms > 60 && diagnostics::Profile().enabled)
                        std::printf("[perf] slow chunk mesh (%d,%d): %lld ms, %zu vertices\n", job.pos.x,
                                    job.pos.z, ms, mesh->Vertices().size());
                    std::lock_guard lock(doneMutex);
                    if (generation.load() == gen && !stopping)
                        done.push_back({job.pos, job.key, gen, std::move(mesh)});
                },
                job.raw <= 1600.0f};
            if (batchCount == batch.size())
                submit();
        }
        submit();
    }

    void LevelRenderer::PrintLoadProfile() const {
        std::printf(
            "[loadprof] submitted %zu, uploaded %zu (%.3f ms each), queue rebuilds %zu (%.3f ms each)\n",
            loadProfile.submitted, loadProfile.uploaded,
            loadProfile.uploadMs / std::max<size_t>(1, loadProfile.uploaded), loadProfile.rebuilds,
            loadProfile.rebuildMs / std::max<size_t>(1, loadProfile.rebuilds));
    }

    double LevelRenderer::RemainingMs() const {
        return std::chrono::duration<double, std::milli>(maintenanceDeadline -
                                                         std::chrono::steady_clock::now())
            .count();
    }

    void LevelRenderer::FillProbe(int radius, float camX, float camZ) {
        const auto now = std::chrono::steady_clock::now();
        const int ccx = static_cast<int>(std::floor(camX / 16.0f)),
                  ccz = static_cast<int>(std::floor(camZ / 16.0f));
        if (info.empty() || probe.start.time_since_epoch().count() == 0 ||
            std::max(std::abs(ccx - probe.cx), std::abs(ccz - probe.cz)) > radius) {
            probe = {};
            probe.start = now;
            probe.cx = ccx;
            probe.cz = ccz;
        }
        int total = 0, visible = 0, settled = 0;
        for (int dz = -radius; dz <= radius; dz++)
            for (int dx = -radius; dx <= radius; dx++) {
                if (!InJavaViewDistance(0, 0, dx, dz, radius))
                    continue;
                const ChunkPos p{ccx + dx, ccz + dz};
                total++;
                if (!shown.contains(p))
                    continue;
                visible++;
                if (!wantKey.contains(p) && !inFlight.contains(p))
                    settled++;
            }
        const double ms = std::chrono::duration<double, std::milli>(now - probe.start).count();
        if (!probe.visibleMs && visible == total)
            probe.visibleMs = ms;
        if (!probe.settledMs && settled == total) {
            probe.settledMs = ms;
            std::printf("[fill] r=%d %d columns: all visible %.0f ms, all settled %.0f ms%s\n", radius, total,
                        probe.visibleMs, probe.settledMs, probe.remesh ? " (remesh)" : "");
            std::fflush(stdout);
            static int rounds =
                PERLIN_ENV("PERLIN_FILL_REMESH") ? std::atoi(PERLIN_ENV("PERLIN_FILL_REMESH")) : 0;
            if (rounds > 0) {
                rounds--;
                InvalidateMeshes();
                probe.start = std::chrono::steady_clock::now();
                probe.visibleMs = probe.settledMs = probe.lastLogMs = 0;
                probe.remesh = true;
            }
        }
        if (!probe.settledMs && ms - probe.lastLogMs >= 500.0) {
            probe.lastLogMs = ms;
            size_t finished = 0;
            {
                std::lock_guard lock(doneMutex);
                finished = done.size() + pendingUploads.size();
            }
            const uint64_t jobs = probeJobs.load();
            int unknown = 0, streaming = 0, gapWait = 0, nbrStreaming = 0;
            const uint64_t nowMs = Level::NowMs();
            for (int dz = -radius; dz <= radius; dz++)
                for (int dx = -radius; dx <= radius; dx++) {
                    const ChunkPos p{ccx + dx, ccz + dz};
                    if (!InJavaViewDistance(0, 0, dx, dz, radius) || shown.contains(p) ||
                        inFlight.contains(p))
                        continue;
                    const auto self = info.find(p);
                    if (self == info.end()) {
                        unknown++;
                        continue;
                    }
                    if (self->second.streaming) {
                        streaming++;
                        continue;
                    }
                    for (int ny = -1; ny <= 1; ny++)
                        for (int nx = -1; nx <= 1; nx++) {
                            const auto n = info.find(ChunkPos{p.x + nx, p.z + ny});
                            if (n == info.end() && nowMs - self->second.readyAt < 80) {
                                gapWait++;
                                nx = ny = 2;
                            } else if (n != info.end() && n->second.streaming &&
                                       nowMs - n->second.firstSeen < 400) {
                                nbrStreaming++;
                                nx = ny = 2;
                            }
                        }
                }
            std::printf(
                "[fill] %.0f ms: visible %d/%d settled %d known %zu want %zu inflight %zu done %zu scale %.2f "
                "jobs %llu remesh %llu avg %.1f ms | hidden: unknown %d streaming %d gap %d nbr %d\n",
                ms, visible, total, settled, info.size(), wantKey.size(), inFlight.size(), finished, 1.0,
                static_cast<unsigned long long>(jobs), static_cast<unsigned long long>(probeRemesh.load()),
                jobs ? static_cast<double>(probeJobUs.load()) / 1000.0 / static_cast<double>(jobs) : 0.0,
                unknown, streaming, gapWait, nbrStreaming);
            std::fflush(stdout);
        }
    }

    void LevelRenderer::Update(Level* level, float camX, float camZ, const Frustum& frustum,
                               Dimension dimension) {
        if (!level)
            return;
        TerrainLighting desiredLighting = TerrainLighting::Java;
        if (options.lightingStyle == "bedrock")
            desiredLighting =
                dimension == Dimension::Nether ? TerrainLighting::BedrockNether : TerrainLighting::Bedrock;
        if (desiredLighting != terrainLighting) {
            terrainLighting = desiredLighting;
            InvalidateMeshes(true);
        }
        if (const uint64_t format = context.MeshFormatEpoch(); format != meshFormatSeen) {
            meshFormatSeen = format;
            InvalidateMeshes();
        }
        if (const uint64_t remap = MesherBlockRemapEpoch(); remap != remapSeen) {
            remapSeen = remap;
            InvalidateMeshes(true);
        }
        if (const uint64_t lighting = lightRegistry.PluginEpoch(); lighting != pluginLightingSeen) {
            pluginLightingSeen = lighting;
            InvalidateMeshes(true);
        }
        if (options.cullInnerLeaves != cullLeavesApplied) {
            cullLeavesApplied = options.cullInnerLeaves;
            MesherSetCullInnerLeaves(cullLeavesApplied);
            InvalidateMeshes(true);
        }
        {
            const auto now = std::chrono::steady_clock::now();
            if (lastUpdate.time_since_epoch().count() != 0) {
                const double dt = std::chrono::duration<double, std::milli>(now - lastUpdate).count();
                if (dt > 0 && dt < 250)
                    frameEma = frameEma * 0.9 + dt * 0.1;
                streamingPacer.Observe(dt, uploadedLastFrame, !pendingUploads.empty());
            }
            uploadedLastFrame = false;
            lastUpdate = now;
            static const double scale = [] {
                const char* v = PERLIN_ENV("PERLIN_WORLD_BUDGET");
                return v ? std::clamp(std::atof(v), 0.02, 0.5) : 0.12;
            }();
            const double budget = MeshMaintenanceMs(frameEma, options.EffectiveFpsCap(), scale);
            maintenanceDeadline = now + std::chrono::microseconds(static_cast<int64_t>(budget * 1000.0));
            uploadBudgetMs = std::max(0.20, budget * 0.65 * streamingPacer.Scale());
        }

        viewChunkX = static_cast<int>(std::floor(camX / 16.0f));
        viewChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        if (level != lastLevel || level->clearCounter.load() != lastClear) {
            lastLevel = level;
            lastClear = level->clearCounter.load();
            ResetAll(*level);
            context.ClearChunkMeshes();
        }
        RefreshMeshDemand();
        ApplyDirty(*level);
        UploadFinishedMeshes();
        EvictFarMeshes();
        if (static const int probeRadius =
                PERLIN_ENV("PERLIN_FILL_PROBE") ? std::atoi(PERLIN_ENV("PERLIN_FILL_PROBE")) : 0;
            probeRadius > 0)
            FillProbe(probeRadius, camX, camZ);
        Schedule(*level, camX, camZ, frustum);
    }

    void LevelRenderer::CollectSpecials(float camX, float camZ, float range,
                                        std::vector<SpecialBlock>& out) const {
        const int reach = static_cast<int>(std::ceil(range / 16.0f)) + 1;
        const int cx = static_cast<int>(std::floor(camX / 16.0f)),
                  cz = static_cast<int>(std::floor(camZ / 16.0f));
        for (int dz = -reach; dz <= reach; dz++)
            for (int dx = -reach; dx <= reach; dx++) {
                const auto it = specials.find(ChunkPos{cx + dx, cz + dz});
                if (it != specials.end())
                    out.insert(out.end(), it->second.begin(), it->second.end());
            }
    }

    void LevelRenderer::Render(const Frustum& frustum, float camX, float camZ) {
        context.SetChunkCullRadius(EffectiveDistance());
        context.DrawChunkMeshes(frustum, camX, camZ);
    }

    std::shared_ptr<MeshReuse> LevelRenderer::TakeReuse(const ChunkPos& pos) {
        std::lock_guard lock(reuseMutex);
        for (auto it = reuseCache.begin(); it != reuseCache.end(); ++it)
            if (it->first == pos) {
                std::shared_ptr<MeshReuse> found = std::move(it->second);
                reuseBytes -= ReuseBytes(*found);
                reuseCache.erase(it);
                return found;
            }
        return std::make_shared<MeshReuse>();
    }

    size_t LevelRenderer::ReuseBytes(const MeshReuse& r) {
        return sizeof(r) + (r.mesh ? r.mesh->RetainedBytes() : 0) +
               (r.cells.capacity() + r.liquid.capacity()) * sizeof(uint16_t) + r.biome.capacity() +
               r.light.capacity();
    }

    void LevelRenderer::KeepReuse(const ChunkPos& pos, std::shared_ptr<MeshReuse> reuse) {
        std::lock_guard lock(reuseMutex);
        if (reuse->generation != generation.load() || !reuseColumns)
            return;
        const size_t bytes = ReuseBytes(*reuse);
        if (bytes > reuseBudget)
            return;
        std::erase_if(reuseCache, [&](const auto& e) {
            if (e.first != pos)
                return false;
            reuseBytes -= ReuseBytes(*e.second);
            return true;
        });
        while (!reuseCache.empty() &&
               (reuseCache.size() >= reuseColumns || bytes > reuseBudget - reuseBytes)) {
            reuseBytes -= ReuseBytes(*reuseCache.back().second);
            reuseCache.pop_back();
        }
        reuseCache.insert(reuseCache.begin(), {pos, std::move(reuse)});
        reuseBytes += bytes;
    }

    void LevelRenderer::DropReuse(const ChunkPos* pos) {
        std::lock_guard lock(reuseMutex);
        if (!pos) {
            reuseCache.clear();
            reuseBytes = 0;
        } else {
            std::erase_if(reuseCache, [&](const auto& e) {
                if (e.first != *pos)
                    return false;
                reuseBytes -= ReuseBytes(*e.second);
                return true;
            });
        }
    }

    void LevelRenderer::BenchmarkMeshing(Level& level, int rounds) {
        const auto start = std::chrono::steady_clock::now();
        size_t quads = 0;
        for (int r = 0; r < rounds; r++)
            for (const auto& entry : meshKey) {
                Tessellator mesh;
                mesh.Begin();
                BuildChunkMesh(level, entry.first, mesh, blocks.get(), biomeTints.get(), nullptr,
                               terrainLighting);
                mesh.End();
                quads += mesh.Vertices().size();
            }
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("[meshbench] %d rounds x %zu chunks: %.1f ms total, %.3f ms/chunk, %zu vertices\n",
                    rounds, meshKey.size(), ms,
                    ms / std::max<size_t>(1, static_cast<size_t>(rounds) * meshKey.size()), quads);
    }

    void LevelRenderer::TickAnimation(uint64_t step) {
        if (!atlasUploaded)
            return;
        blocks->PollAnimation(step, [&](int tile, const uint8_t* rgba) {
            context.UpdateAtlasRegion(tile, rgba);
        });
    }
}
