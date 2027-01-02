#include "client/systems/renderer/LevelRenderer.hpp"
#include "util/Log.hpp"
#include "util/RenderWorkerBudget.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <utility>

namespace perlin {
    void LevelRenderer::OnMeshUploadFailure(std::chrono::steady_clock::time_point now) {
        // Let evicted pages retire across GPU frames before retrying an allocation.
        meshUploadRetryAt = now + std::chrono::milliseconds(250);
        const int radius = EffectiveDistance();
        constexpr int minGpuRadius = 4;
        if (radius > minGpuRadius) {
            // Recover a band of arena space instead of removing isolated visible columns.
            gpuMeshRadius = std::max(minGpuRadius, radius - std::max(1, radius / 8));
            Log("render",
                "Chunk upload failed; lowering terrain radius from {} to {} until the level changes", radius,
                gpuMeshRadius);
            RefreshMeshDemand();
        }
    }

    void LevelRenderer::UploadFinishedMeshes() {
        if (std::chrono::steady_clock::now() < meshUploadRetryAt)
            return;
        constexpr double unattendedUploadShare = 8.0;
        // Only transfer newly completed results, never shift the entire deferred
        // queue back into the worker queue every frame.
        const uint32_t current = generation.load();
        const auto accept = [&](MeshResult& result) {
            if (result.generation != current)
                return;
            if (result.ms > 0.0f)
                meshJobMs = meshJobMs > 0.0 ? meshJobMs * 0.95 + result.ms * 0.05 : result.ms;
            pendingUploads.push_back(std::move(result));
        };
        // Only the render thread consumes results. Drain bursts in one queue operation.
        if (MeshResult first{}; TakeMesh(first)) {
            accept(first);
            std::array<MeshResult, 16> batch;
            while (const size_t n = completedMeshes.try_dequeue_bulk(batch.begin(), batch.size()))
                for (size_t i = 0; i < n; ++i)
                    accept(batch[i]);
            while (hasOverflow.load(std::memory_order_acquire) && TakeMesh(first))
                accept(first);
        }
        // The column of a block that the player broke or placed should get the first upload budget,
        // including when the previous mesh was already waiting for upload.
        if (!localEdits.empty()) {
            const auto next = std::ranges::find_if(pendingUploads, [&](const MeshResult& result) {
                return localEdits.contains(result.pos);
            });
            if (next != pendingUploads.end())
                std::iter_swap(next, pendingUploads.begin());
        }
        const bool limited = pace != BuildPace::Export && buildTune.maxUploads > 0;
        if (limited)
            std::ranges::stable_partition(pendingUploads, [&](const MeshResult& result) {
                return BesidePlayer(result.pos);
            });
        const auto uploadStart = std::chrono::steady_clock::now();
        size_t& uploaded = frameUploads;
        uint64_t& bytes = frameUploadBytes;
        size_t examined = 0;
        // Without a player the limit only bounds the memory of one frame.
        const double share = pace == BuildPace::Smooth ? streamingPacer.Scale() : unattendedUploadShare;
        const uint64_t byteBudget =
            std::max<uint64_t>(1ull << 20, static_cast<uint64_t>(static_cast<double>(uploadBytes) * share));
        while (!pendingUploads.empty()) {
            if (examined++ && (examined % 4 == 0) && RemainingMs() <= 0)
                break;
            MeshResult& r = pendingUploads.front();
            // A pause only stops new work. Held results would fill every slot and block the columns beside the player.
            if (limited && uploaded >= static_cast<size_t>(buildTune.maxUploads) && !BesidePlayer(r.pos))
                break;
            // Never remove a replacement job's in-flight marker when an old
            // world/asset generation completes late.
            if (r.generation != current) {
                pendingUploads.pop_front();
                continue;
            }
            const auto key = meshKey.find(r.pos);
            if (!r.upload.snapshotKey || key == meshKey.end() || key->second != r.key ||
                (r.upload.unchanged ? !shown.contains(r.pos) : !r.mesh) ||
                !demandView.Retain(r.pos.x, r.pos.z)) {
                inFlight.erase(r.pos);
                if (key != meshKey.end() && key->second == r.key)
                    meshKey.erase(key);
                DropReuse(&r.pos);
                Recompute(r.pos);
                if (wantKey.contains(r.pos))
                    queueForce = true;
                pendingUploads.pop_front();
                continue;
            }
            const auto finish = [&] {
                inFlight.erase(r.pos);
                // The worker can see newer data than the job was submitted
                // with. Compare its actual snapshot with the latest demand,
                // including a neighbour that arrived and left during the job.
                if (key->second != *r.upload.snapshotKey) {
                    key->second = *r.upload.snapshotKey;
                    Recompute(r.pos);
                }
                if (wantKey.contains(r.pos))
                    queueForce = true;
                else
                    localEdits.erase(r.pos);
            };
            if (r.upload.unchanged) {
                finish();
                pendingUploads.pop_front();
                continue;
            }
            uint64_t meshBytes = r.mesh->Vertices().size() * sizeof(Vertex) + r.mesh->packVertices.size();
            for (int layer = 0; layer < kRenderLayerCount; ++layer)
                meshBytes += r.mesh->Indices(static_cast<RenderLayer>(layer)).size() * sizeof(uint32_t);
            if (!CanUploadMesh(bytes, meshBytes, byteBudget, uploaded))
                break;
            const auto u0 = std::chrono::steady_clock::now();
            // Always admit one valid result to guarantee progress for large meshes.
            if (uploaded) {
                using Ms = std::chrono::duration<double, std::milli>;
                const double remaining = std::min(Ms(maintenanceDeadline - u0).count(),
                                                  uploadBudgetMs - Ms(u0 - uploadStart).count());
                if (!streamingPacer.Fits(meshBytes, remaining))
                    break;
            }
            if (!context.UpdateChunkMesh(r.pos.x, r.pos.z, *r.mesh, ++meshVersion)) {
                OnMeshUploadFailure(std::chrono::steady_clock::now());
                break;
            }
            finish();
            shown.insert(r.pos);
            const double elapsed =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - u0).count();
            streamingPacer.RecordUpload(meshBytes, elapsed);
            loadProfile.uploaded++;
            loadProfile.uploadMs += elapsed;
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

    std::shared_ptr<MeshReuse> LevelRenderer::TakeReuse(const ChunkPos& pos) {
        std::unique_lock lock(reuseMutex);
        for (auto it = reuseCache.begin(); it != reuseCache.end(); ++it)
            if (it->first == pos) {
                std::shared_ptr<MeshReuse> found = std::move(it->second);
                reuseBytes -= ReuseBytes(*found);
                reuseCache.erase(it);
                return found;
            }
        lock.unlock();
        return std::make_shared<MeshReuse>();
    }

    size_t LevelRenderer::ReuseBytes(const MeshReuse& r) {
        return sizeof(r) + (r.mesh ? r.mesh->RetainedBytes() : 0) +
               (r.cells.capacity() + r.liquid.capacity()) * sizeof(uint16_t) + r.biome.capacity() +
               r.light.capacity();
    }

    void LevelRenderer::KeepReuse(const ChunkPos& pos, std::shared_ptr<MeshReuse> reuse) {
        // Evicted meshes can release megabytes and return objects to a
        // second pool. Destroy them after releasing the cache mutex.
        static thread_local std::vector<std::shared_ptr<MeshReuse>> retired;
        const size_t bytes = ReuseBytes(*reuse);
        if (bytes > reuseBudget || !reuseColumns)
            return;
        retired.reserve(reuseColumns);
        std::unique_lock lock(reuseMutex);
        if (reuse->generation != generation.load())
            return;
        for (auto it = reuseCache.begin(); it != reuseCache.end(); ++it) {
            if (it->first == pos) {
                reuseBytes -= ReuseBytes(*it->second);
                retired.push_back(std::move(it->second));
                reuseCache.erase(it);
                break;
            }
        }
        while (!reuseCache.empty() &&
               (reuseCache.size() >= reuseColumns || bytes > reuseBudget - reuseBytes)) {
            reuseBytes -= ReuseBytes(*reuseCache.back().second);
            retired.push_back(std::move(reuseCache.back().second));
            reuseCache.pop_back();
        }
        reuseCache.insert(reuseCache.begin(), {pos, std::move(reuse)});
        reuseBytes += bytes;
        lock.unlock();
        retired.clear();
    }

    void LevelRenderer::DropReuse(const ChunkPos* pos) {
        std::shared_ptr<MeshReuse> removed;
        decltype(reuseCache) all;
        std::lock_guard lock(reuseMutex);
        if (!pos) {
            all.swap(reuseCache);
            reuseBytes = 0;
        } else {
            for (auto it = reuseCache.begin(); it != reuseCache.end(); ++it)
                if (it->first == *pos) {
                    removed = std::move(it->second);
                    reuseBytes -= ReuseBytes(*removed);
                    reuseCache.erase(it);
                    break;
                }
        }
    }
}
