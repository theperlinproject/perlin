#include "client/systems/renderer/LevelRenderer.hpp"
#include "util/RenderWorkerBudget.hpp"
#include <algorithm>
#include <chrono>
#include <utility>

namespace perlin {
    void LevelRenderer::UploadFinishedMeshes() {
        constexpr double unattendedUploadShare = 8.0;
        // Only transfer newly completed results, never shift the entire deferred
        // queue back into the worker queue every frame.
        {
            std::unique_lock lock(doneMutex, std::try_to_lock);
            if (lock.owns_lock() && !done.empty())
                drainedDone.swap(done);
        }
        for (auto& result : drainedDone)
            pendingUploads.push_back(std::move(result));
        drainedDone.clear();
        // A replacement for a broken block should get the first upload budget,
        // including when the previous mesh was already waiting for upload.
        if (!localBreaks.empty()) {
            const auto next = std::ranges::find_if(pendingUploads, [&](const MeshResult& result) {
                return localBreaks.contains(result.pos);
            });
            if (next != pendingUploads.end())
                std::iter_swap(next, pendingUploads.begin());
        }
        const uint32_t current = generation.load();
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
                if (localBreaks.contains(r.pos))
                    queueForce = true;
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
            inFlight.erase(r.pos);
            if (wantKey.contains(r.pos))
                queueForce = true;
            else
                localBreaks.erase(r.pos);
            context.UpdateChunkMesh(r.pos.x, r.pos.z, *r.mesh, ++meshVersion);
            if (horizon && r.surface)
                horizon->Record(r.pos, *r.surface);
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
        // Evicted meshes can release megabytes and return objects to a
        // second pool. Destroy them after releasing the cache mutex.
        static thread_local std::vector<std::shared_ptr<MeshReuse>> retired;
        std::unique_lock lock(reuseMutex);
        if (reuse->generation != generation.load() || !reuseColumns)
            return;
        const size_t bytes = ReuseBytes(*reuse);
        if (bytes > reuseBudget)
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
