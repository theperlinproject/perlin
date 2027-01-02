#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/chunk/MeshJobLease.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Platform.hpp"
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
        for (const auto& [pos, request] : wantKey) {
            if (!request.Ready(now)) {
                queueWakeMs = std::min(queueWakeMs, request.earliest);
                continue;
            }
            if (inFlight.contains(pos))
                continue;
            const float dx = pos.x * 16.0f + 8.0f - camX;
            const float dz = pos.z * 16.0f + 8.0f - camZ;
            const float d = dx * dx + dz * dz;
            const float x0 = pos.x * 16.0f, z0 = pos.z * 16.0f;
            const bool visible =
                frustum.Visible(x0, static_cast<float>(Chunk::MIN_Y), z0, x0 + 16.0f,
                                static_cast<float>(Chunk::MIN_Y + Chunk::HEIGHT), z0 + 16.0f);
            // Bound the off-screen penalty. Nearby ground behind the camera
            // must not wait for the entire visible horizon to finish loading.
            const bool edit = localEdits.contains(pos);
            const bool urgent = d <= 40.0f * 40.0f;
            const float priority = edit ? -1.0f : urgent ? d :
                d + (visible ? 0.0f : 96.0f * 96.0f) + (shown.contains(pos) ? 1024.0f : 0.0f);
            queue.push_back({priority, d, pos, request.key});
        }
        // An in-flight column cannot be submitted again until its result
        // lands. UploadFinishedMeshes wakes the queue if it still needs work.
        if (!queue.empty())
            queueWakeMs = 0;
        // Select the best ready jobs only after visibility/ready filtering.
        // Sorting thousands of entries that cannot be submitted this frame
        // wastes CPU and can push visible chunks out of the retained window.
        const size_t queueLimit = std::max<size_t>(128, maxInFlight * 16);
        SelectMeshQueue(queue, queueLimit, [](const Pending& a, const Pending& b) {
            if (a.distance != b.distance)
                return a.distance < b.distance;
            if (a.raw != b.raw)
                return a.raw < b.raw;
            return a.pos.z != b.pos.z ? a.pos.z < b.pos.z : a.pos.x < b.pos.x;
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
        maxInFlight = MeshJobsInFlight(meshThreads, frameEma, meshJobMs, platform::kMobile);
        const bool async = atlasUploaded && blocks->Complete() && biomeTints->Ready();
        size_t freeSlots = async ? (maxInFlight > inFlight.size() ? maxInFlight - inFlight.size() : 0) : 64;
        bool urgentOnly = false;
        if (!freeSlots && async) {
            if (localEdits.empty() && (++urgentTick & 3) != 0)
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
            (queueForce && (smallQueue || !localEdits.empty() || sinceBuild > 40.0)) ||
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
            if (std::chrono::steady_clock::now() < meshUploadRetryAt)
                return;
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
                    inFlight.contains(job.pos) || !demandView.Contains(job.pos.x, job.pos.z))
                    continue;
                taken++;
                meshKey[job.pos] = job.key;
                wantKey.erase(w);
                Tessellator mesh;
                mesh.Begin();
                BuildChunkMesh(level, job.pos, mesh, blocks.get(), biomeTints.get(), nullptr, terrainLighting,
                               nullptr, cullLeavesApplied);
                mesh.End();
                if (!context.UpdateChunkMesh(job.pos.x, job.pos.z, mesh, ++meshVersion)) {
                    meshKey.erase(job.pos);
                    Recompute(job.pos);
                    OnMeshUploadFailure(std::chrono::steady_clock::now());
                    break;
                }
                localEdits.erase(job.pos);
                shown.insert(job.pos);
            }
            return;
        }

        // A custom block build is waiting for the workers to finish with the
        // live library; do not hand them new work until it has run.
        if (customBuildDraining)
            return;
        size_t admitted = 0;
        // TryAvailable is only a snapshot of a shared pool. Commit demand on
        // the render thread only after admission, before consuming any results.
        size_t tunedSlots = freeSlots;
        if (async && pace != BuildPace::Export && (buildTune.pause || buildTune.maxMeshing > 0)) {
            const size_t most = buildTune.pause ? 0 : static_cast<size_t>(buildTune.maxMeshing);
            tunedSlots = most - std::min(most, inFlight.size());
        }
        struct Admission {
            Pending request;
            std::shared_ptr<std::atomic_bool> cancelled;
        };
        constexpr size_t batchSize = 4;
        std::array<ThreadPool::Job, batchSize> batch{};
        std::array<Admission, batchSize> admissions{};
        size_t batchStart = queueHead;
        size_t batchCount = 0;
        const auto submit = [&] {
            const auto jobs = std::span(batch).first(batchCount);
            // A zero-worker pool executes inline and never waits on capacity.
            const bool accepted = workers.Size() ? workers.TrySubmitBatch(jobs) : workers.SubmitBatch(jobs);
            if (!accepted) {
                queueHead = batchStart;
                return false;
            }
            for (auto& [job, cancelled] : std::span(admissions).first(batchCount)) {
                meshKey[job.pos] = job.key;
                wantKey.erase(job.pos);
                inFlight.emplace(job.pos, std::move(cancelled));
            }
            loadProfile.submitted += batchCount;
            batchCount = 0;
            batchStart = queueHead;
            return true;
        };
        while (freeSlots > 0 && queueHead < queue.size()) {
            if (admitted && RemainingMs() <= 0)
                break;
            const Pending job = queue[queueHead];
            if (urgentOnly && job.distance > urgentDistanceSquared) {
                break;
            }
            queueHead++;
            const auto w = wantKey.find(job.pos);
            if (w == wantKey.end() || w->second.key != job.key || !w->second.Ready(nowMs) ||
                inFlight.contains(job.pos) || !demandView.Contains(job.pos.x, job.pos.z))
                continue;
            if (!tunedSlots && !BesidePlayer(job.pos))
                continue;
            tunedSlots -= tunedSlots > 0;
            freeSlots--;
            ++admitted;
            const bool remesh = meshKey.contains(job.pos);
            auto cancelled = std::make_shared<std::atomic_bool>(false);
            admissions[batchCount] = {job, cancelled};

            const uint32_t gen = generation.load();
            Level* target = &level;
            batch[batchCount++] = {
                [this, target, job, gen, remesh, cancelled, prioritize = fastBuild, lib = blocks,
                 tints = biomeTints, lighting = terrainLighting, cullLeaves = cullLeavesApplied,
                 lease = MeshJobLease(meshJobsOutstanding)] {
                    const auto obsolete = [&] {
                        return stopping || generation.load() != gen;
                    };
                    const auto cancel = [&] {
                        if (obsolete())
                            return true;
                        if (!cancelled->load(std::memory_order_relaxed))
                            return false;
                        if (!obsolete())
                            PublishMesh({job.pos, job.key, gen, {}, {}});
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
                    MeshUploadInfo upload;
                    BuildChunkMesh(*target, job.pos, *mesh, lib.get(), tints.get(), reuse.get(), lighting,
                                   &upload, cullLeaves);
                    if (cancel())
                        return;
                    if (upload.snapshotKey && !upload.unchanged) {
                        mesh->End(true);
                        mesh->ComputeBounds();
                        context.PrepareChunkMesh(*mesh);
                        if (reuse)
                            reuse->mesh = mesh;
                    } else {
                        mesh.reset();
                    }
                    if (cancel())
                        return;
                    if (reuse && upload.snapshotKey && generation.load() == gen)
                        KeepReuse(job.pos, std::move(reuse));
                    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                        std::chrono::steady_clock::now() - t0)
                                        .count();
                    const long long ms = us / 1000;
                    probeJobs++;
                    probeJobUs += static_cast<uint64_t>(us);
                    if (remesh)
                        probeRemesh++;
                    if (mesh && ms > 60 && diagnostics::Profile().enabled)
                        std::printf("[perf] slow chunk mesh (%d,%d): %lld ms, %zu vertices\n", job.pos.x,
                                    job.pos.z, ms, mesh->Vertices().size());
                    if (!obsolete())
                        PublishMesh({job.pos, job.key, gen, std::move(mesh), upload,
                                        static_cast<float>(us) / 1000.0f});
                },
                job.distance <= urgentDistanceSquared};
            if (batchCount == batch.size() && !submit())
                return;
        }
        submit();
    }

    double LevelRenderer::RemainingMs() const {
        return std::chrono::duration<double, std::milli>(maintenanceDeadline -
                                                         std::chrono::steady_clock::now())
            .count();
    }
}
