#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/chunk/MeshJobLease.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/WorkerPriority.hpp"
#include "util/RenderWorkerBudget.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <utility>
#include <span>

namespace perlin {
    void LevelRenderer::RebuildQueue(float camX, float camZ, const Frustum& frustum, uint64_t now) {
        const auto t0 = std::chrono::steady_clock::now();
        queue.clear();
        queueHead = 0;
        queueRadius = EffectiveDistance();
        const int camChunkX = static_cast<int>(std::floor(camX / 16.0f)),
                  camChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        queueCamX = camChunkX;
        queueCamZ = camChunkZ;
        queueWakeMs = std::numeric_limits<uint64_t>::max();
        bool hasInFlight = false;
        for (const auto& [pos, request] : wantKey) {
            if (!request.Ready(now)) {
                queueWakeMs = std::min(queueWakeMs, request.earliest);
                continue;
            }
            if (inFlight.contains(pos)) {
                hasInFlight = true;
                continue;
            }
            const float dx = pos.x * 16.0f + 8.0f - camX;
            const float dz = pos.z * 16.0f + 8.0f - camZ;
            const float d = dx * dx + dz * dz;
            const float x0 = pos.x * 16.0f, z0 = pos.z * 16.0f;
            const bool visible =
                frustum.Visible(x0, static_cast<float>(Chunk::MIN_Y), z0, x0 + 16.0f,
                                static_cast<float>(Chunk::MIN_Y + Chunk::HEIGHT), z0 + 16.0f);
            const float priority = !localBreaks.empty() && localBreaks.contains(pos) ? -1.0f
                                   : visible                                         ? d
                                                                                     : d + 1e9f;
            queue.push_back({priority, d, pos, request.key});
        }
        // Sleep only when every pending column is waiting on time. A dirty
        // notification or view change always overrides this deadline.
        if (!queue.empty() || hasInFlight)
            queueWakeMs = 0;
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
        constexpr float urgentDistanceSquared = 40.0f * 40.0f;
        const bool async = atlasUploaded && blocks->Complete() && biomeTints->Ready();
        size_t freeSlots = async ? (maxInFlight > inFlight.size() ? maxInFlight - inFlight.size() : 0) : 64;
        bool urgentOnly = false;
        if (!freeSlots && async) {
            if (localBreaks.empty() && (++urgentTick & 3) != 0)
                return;
            const size_t urgentLimit = maxInFlight + 3;
            if (inFlight.size() >= urgentLimit)
                return;
            freeSlots = urgentLimit - inFlight.size();
            urgentOnly = true;
        }

        if (async) {
            freeSlots = std::min(freeSlots, workers.TryAvailable());
            if (!freeSlots)
                return;
        }
        const auto tnow = std::chrono::steady_clock::now();
        const double sinceBuild = std::chrono::duration<double, std::milli>(tnow - queueBuilt).count();
        const bool drained = queueHead >= queue.size();
        const int camChunkX = static_cast<int>(std::floor(camX / 16.0f)),
                  camChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        const bool moved = camChunkX != queueCamX || camChunkZ != queueCamZ;
        // Meshes wait a moment for neighbours that may still arrive. An export holds the replay at one
        // instant, so once a pass brings no chunk change there is nothing left to wait for.
        const bool settled = pace == BuildPace::Export && !dirtyDeferred && this->drained.empty();
        const uint64_t nowMs = settled ? std::numeric_limits<uint64_t>::max() : Level::NowMs();
        if (drained && !queueForce && !moved && nowMs < queueWakeMs)
            return;
        const bool waking = drained && queueWakeMs && nowMs >= queueWakeMs;
        const bool smallQueue = wantKey.size() < 4096;
        if (waking || queueRadius != EffectiveDistance() ||
            (queueForce && (smallQueue || !localBreaks.empty() || sinceBuild > 40.0)) ||
            (drained && sinceBuild > (smallQueue ? 0.0 : 25.0)) ||
            (moved && sinceBuild > (smallQueue ? 0.0 : 120.0)) || sinceBuild > (smallQueue ? 60.0 : 250.0)) {
            if (urgentOnly && wantKey.size() > 128 && !HasUrgentMesh(camChunkX, camChunkZ, [&](int x, int z) {
                    const ChunkPos pos{x, z};
                    const auto w = wantKey.find(pos);
                    return w != wantKey.end() && w->second.Ready(nowMs) && !inFlight.contains(pos);
                }))
                return;
            RebuildQueue(camX, camZ, frustum, nowMs);
        }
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
                if (taken && (RemainingMs() <= 0 ||
                              std::chrono::steady_clock::now() - start > std::chrono::milliseconds(6)))
                    break;
                const Pending job = queue[queueHead++];
                const auto w = wantKey.find(job.pos);
                if (w == wantKey.end() || w->second.key != job.key || !w->second.Ready(nowMs) ||
                    !demandView.Contains(job.pos.x, job.pos.z))
                    continue;
                taken++;
                localBreaks.erase(job.pos);
                meshKey[job.pos] = job.key;
                wantKey.erase(w);
                Tessellator mesh;
                mesh.Begin();
                BuildChunkMesh(level, job.pos, mesh, blocks.get(), biomeTints.get(), nullptr,
                               terrainLighting);
                mesh.End();
                context.UpdateChunkMesh(job.pos.x, job.pos.z, mesh, ++meshVersion);
                if (horizon)
                    horizon->Record(job.pos, SampleTerrain(job.pos, mesh));
                shown.insert(job.pos);
            }
            return;
        }

        // A custom block build is waiting for the workers to finish with the
        // live library; do not hand them new work until it has run.
        if (customBuildDraining)
            return;
        size_t admitted = 0;
        // Publish a few jobs at a time: workers can start immediately while
        // the render thread prepares the next group of snapshots.
        std::array<ThreadPool::Job, 4> batch{};
        size_t batchCount = 0;
        const auto submit = [&] {
            workers.SubmitBatch(std::span(batch).first(batchCount));
            batchCount = 0;
        };
        while (freeSlots > 0 && queueHead < queue.size()) {
            if (admitted && RemainingMs() <= 0)
                break;
            const Pending job = queue[queueHead];
            if (urgentOnly && job.raw > urgentDistanceSquared) {
                break;
            }
            queueHead++;
            const auto w = wantKey.find(job.pos);
            if (w == wantKey.end() || w->second.key != job.key || !w->second.Ready(nowMs) ||
                inFlight.contains(job.pos) || !demandView.Contains(job.pos.x, job.pos.z))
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
                [this, target, job, gen, remesh, cancelled, prioritize = fastBuild, lib = blocks,
                 tints = biomeTints, lighting = terrainLighting, captureSurface = bool(horizon),
                 sample = terrainSeed ? SampleTerrainGrid : SampleTerrain,
                 lease = MeshJobLease(meshJobsOutstanding)] {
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
                    const NormalPriorityScope priority(prioritize);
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
                    std::unique_ptr<ChunkSurface> surface;
                    if (captureSurface)
                        surface = std::make_unique<ChunkSurface>(sample(job.pos, *mesh));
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
                        done.push_back({job.pos, job.key, gen, std::move(mesh), std::move(surface)});
                },
                job.raw <= urgentDistanceSquared};
            if (batchCount == batch.size())
                submit();
        }
        submit();
    }

    double LevelRenderer::RemainingMs() const {
        return std::chrono::duration<double, std::milli>(maintenanceDeadline -
                                                         std::chrono::steady_clock::now())
            .count();
    }
}
