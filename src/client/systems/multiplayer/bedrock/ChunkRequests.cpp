#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/ChunkRingScan.hpp"
#include "util/Log.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <unordered_set>

namespace perlin {
    using proto::SubchunkRequestPacket;
    void bedrock::ChunkPipeline::QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count,
                                                       bool distant) {
        const auto target = game.NetLevel().CaptureChunkWriteTarget(cx, cz);
        bool idle = false;
        {
            std::lock_guard<std::mutex> lk(requestMutex);
            auto column = columns.find({cx, cz});
            auto* info = column == columns.end() ? nullptr : &column->second;
            if (info && info->incarnation != target.incarnation) {
                info->installed = 0;
                info->incarnation = target.incarnation;
            }
            for (int i = 0; i < count; i++) {
                if (info && info->dim == dim && (info->installed & info->Bit(firstSubY + i)))
                    continue;
                auto key = bedrock::SubChunkQueue::Key{dim, cx, firstSubY + i, cz};
                if (!requestedSlots.insert(key).second)
                    continue;
                colPending[{cx, cz}]++;
                retries.erase(key);
                (distant ? reqQueueFar : reqQueue).push(key);
            }
            idle = colPending.find({cx, cz}) == colPending.end();
        }
        if (idle)
            game.NetLevel().MarkComplete(cx, cz);
    }

    void bedrock::ChunkPipeline::Reload() {
        std::lock_guard commitLock(commitMutex);
        loadOrder.Synchronize(game.NetLevel().IngestGeneration());
        std::vector<std::pair<ChunkPos, bedrock::ChunkPipeline::ColumnInfo>> cols;
        {
            std::lock_guard<std::mutex> lk(requestMutex);
            for (const auto& [pos, info] : columns)
                cols.emplace_back(
                    pos, bedrock::ChunkPipeline::ColumnInfo{info.dim, info.firstSubY, info.slots, {}});
            ClearRequests();
            for (auto& entry : columns)
                entry.second.installed = 0;
        }
        for (const auto& [pos, info] : cols) {
            if (info.dim != game.World().dimensionId)
                continue;
            const bool distant = std::max(std::abs(pos.x - game.Loading().viewCenterChunk[0]),
                                          std::abs(pos.z - game.Loading().viewCenterChunk[1])) > nearRadius;
            if (distant) {
                const int take = std::min(info.slots, 3);
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY + info.slots - take, take, true);
            } else {
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots);
            }
        }
        game.NetLevel().MarkAllDirty();
        Log("chunk", "reload requested for {} columns", cols.size());
    }

    void bedrock::ChunkPipeline::DropSlot(const bedrock::SubChunkQueue::Key& key,
                                          std::vector<std::pair<int, int>>& completed) {
        if (requestedSlots.erase(key) == 0)
            return;
        const std::pair<int, int> column{key.x, key.z};
        const auto it = colPending.find(column);
        if (it != colPending.end() && --it->second <= 0) {
            colPending.erase(it);
            completed.push_back(column);
        }
    }

    void bedrock::ChunkPipeline::FinishColumns(const std::vector<std::pair<int, int>>& finished) {
        for (const auto& column : finished)
            game.NetLevel().MarkComplete(column.first, column.second);
    }

    void bedrock::ChunkPipeline::CompleteRequest(const bedrock::SubChunkQueue::Key& key, bool retry,
                                                  uint64_t installedIn, int section) {
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(requestMutex);
            if (installedIn) {
                const auto it = columns.find({key.x, key.z});
                if (it != columns.end() && it->second.dim == key.dimension &&
                    it->second.incarnation == installedIn)
                    it->second.installed |= it->second.Bit(section);
            }
            inflight.erase(key);
            if (retry && requestedSlots.contains(key) &&
                ++retries[key] <= bedrock::ChunkPipeline::kMaxSubChunkRetries) {
                reqQueue.push(key);
                return;
            }
            retries.erase(key);
            DropSlot(key, completed);
        }
        FinishColumns(completed);
    }

    int bedrock::ChunkPipeline::PendingSubChunkRequests() const {
        std::lock_guard<std::mutex> lk(requestMutex);
        return static_cast<int>(reqQueue.size());
    }

    void bedrock::ChunkPipeline::FillUnstreamedColumns() {
        auto& loading = game.Loading();
        auto& world = game.World();

        const auto now = std::chrono::steady_clock::now();
        if (now - lastFill < std::chrono::milliseconds(750))
            return;
        const auto lastColumn = lastColumnMs.load();
        if (!lastColumn || static_cast<int64_t>(Level::NowMs()) - lastColumn < 1500)
            return;
        std::unique_lock commitLock(commitMutex, std::try_to_lock);
        if (!commitLock.owns_lock())
            return;
        loadOrder.Synchronize(game.NetLevel().IngestGeneration());
        if (lastColumn != lastColumnMs.load())
            return;
        lastFill = now;
        const int cx = loading.viewCenterChunk[0], cz = loading.viewCenterChunk[1];
        int radius = loading.chunkRadius;
        if (const int granted = loading.grantedRadius; granted > 0)
            radius = std::min(radius, granted);
        if (loading.viewRadiusChunks > 0)
            radius = std::min(radius, loading.viewRadiusChunks);
        const DimensionRange& dim = ChunkCodec::Dimension(world.dimensionId);
        constexpr size_t kPerScan = 48;
        std::vector<ChunkPos> missing;
        missing.reserve(kPerScan);
        {
            std::lock_guard<std::mutex> lk(requestMutex);
            VisitChunkRings(radius, [&](int dx, int dz) {
                if (!seenColumns.contains({cx + dx, cz + dz}))
                    missing.push_back({cx + dx, cz + dz});
                return missing.size() < kPerScan;
            });
        }
        if (missing.empty())
            return;
        for (const ChunkPos& p : missing) {
            const bool distant = std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > nearRadius;
            game.NetLevel().EnsureChunk(p.x, p.z, true, distant);
            {
                std::lock_guard<std::mutex> lk(requestMutex);
                seenColumns.insert({p.x, p.z});
                ColumnInfo& c = AddColumn(p);
                c.dim = world.dimensionId;
                c.firstSubY = dim.MinSubChunk();
                c.slots = dim.SectionCount();
            }
            if (distant) {
                QueueSubChunkRequests(world.dimensionId, p.x, p.z, dim.MinSubChunk() + 6, 8, true);
            } else {
                QueueSubChunkRequests(world.dimensionId, p.x, p.z, dim.MinSubChunk(), dim.SectionCount(),
                                      false);
            }
        }
        filledColumns += missing.size();
        static int logged = 0;
        if (logged++ < 8)
            Log("chunk",
                "client-side generation: requesting {} columns the server did not stream ({} so far, radius "
                "{})",
                missing.size(), filledColumns, radius);
    }

    void bedrock::ChunkPipeline::UpdateColumnLod() {
        auto& loading = game.Loading();

        const int cx = loading.viewCenterChunk[0], cz = loading.viewCenterChunk[1];
        if (cx == lodScanCentre[0] && cz == lodScanCentre[1] && nearRadius == lodScanRadius)
            return;
        std::unique_lock commitLock(commitMutex, std::try_to_lock);
        if (!commitLock.owns_lock())
            return;
        loadOrder.Synchronize(game.NetLevel().IngestGeneration());
        // Only server-requestable columns can change LOD. Snapshot keys,
        // leaving heavy biome payloads in place until a promotion is needed.
        std::vector<ChunkPos> candidates, demote;
        {
            std::unique_lock lk(requestMutex, std::try_to_lock);
            if (!lk.owns_lock())
                return;
            candidates.reserve(columns.size());
            for (const auto& entry : columns)
                candidates.push_back(entry.first);
        }
        if (!candidates.empty()) {
            std::shared_lock lk(game.NetLevel().mutex, std::try_to_lock);
            if (!lk.owns_lock())
                return;
            std::erase_if(candidates, [&](const ChunkPos& p) {
                const auto distance = std::max(std::abs(int64_t(p.x) - cx), std::abs(int64_t(p.z) - cz));
                if (distance > nearRadius && distance <= int64_t(nearRadius) + 3)
                    return true;
                const auto found = game.NetLevel().chunks.find(p);
                const bool loaded = found != game.NetLevel().chunks.end() && !found->second.lodOnly;
                if (loaded && distance > nearRadius)
                    demote.push_back(p);
                return loaded || distance > nearRadius;
            });
        }
        std::vector<std::pair<ChunkPos, ColumnInfo>> promote;
        if (!candidates.empty()) {
            std::unique_lock lk(requestMutex, std::try_to_lock);
            if (!lk.owns_lock())
                return;
            promote.reserve(candidates.size());
            for (const ChunkPos& p : candidates)
                if (const auto found = columns.find(p); found != columns.end())
                    promote.emplace_back(p, found->second);
        }
        // A busy lock above must leave the scan eligible for the next frame.
        lodScanRadius = nearRadius;
        lodScanCentre[0] = cx;
        lodScanCentre[1] = cz;
        for (const ChunkPos& p : demote) {
            game.NetLevel().RemoveChunk(p.x, p.z);
            game.BlockEntities().RemoveChunk(p.x, p.z);
            game.World().NoteModChunk(false, p.x, p.z);
        }
        if (!demote.empty()) {
            std::lock_guard<std::mutex> lk(requestMutex);
            const std::unordered_set<ChunkPos, ChunkPosHash> discarded(demote.begin(), demote.end());
            ForgetColumnRequestsIf([&](const ChunkPos& p) {
                return discarded.contains(p);
            });
        }
        for (const auto& [pos, info] : promote) {
            if (info.slots <= 0)
                continue;
            if (!game.NetLevel().PromoteLodOnly(pos.x, pos.z)) {
                game.NetLevel().EnsureChunk(pos.x, pos.z, true, false);
                std::lock_guard<std::mutex> lk(requestMutex);
                seenColumns.insert({pos.x, pos.z});
            }
            ApplyBiomeColumn(pos.x, pos.z, info.biomes.data(), info.biomes.size(),
                             ChunkCodec::Dimension(info.dim));
            QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots, false);
        }
    }

    void bedrock::ChunkPipeline::PumpRequests(int budget) {
        constexpr size_t kMaxBatch = 32;
        if (game.Connection().Cancelled() || game.Connection().transferring ||
            game.Connection().transferRequested || !game.Connection().InGame())
            return;
        const auto now = std::chrono::steady_clock::now();
        // Timeouts are measured in seconds. Avoid contending with chunk
        // publication on every frame. A zero budget explicitly pumps cleanup.
        if (!budget || now >= nextBlobSweep)
            RetryBlobWaits();
        if (cacheStalled)
            return;
        std::vector<std::pair<int, int>> completed;
        if (!budget || now >= nextRequestSweep) {
            std::unique_lock lk(requestMutex, std::try_to_lock);
            if (!lk.owns_lock())
                return;
            nextRequestSweep = now + std::chrono::milliseconds(100);
            for (auto it = inflight.begin(); it != inflight.end();) {
                if (now - it->second < std::chrono::seconds(5)) {
                    ++it;
                    continue;
                }
                auto key = it->first;
                it = inflight.erase(it);
                if (requestedSlots.contains(key) &&
                    ++retries[key] <= bedrock::ChunkPipeline::kMaxSubChunkRetries) {
                    reqQueue.push(key);
                } else {
                    retries.erase(key);
                    DropSlot(key, completed);
                }
            }
        }
        FinishColumns(completed);
        const auto deadline = now + std::chrono::microseconds(game.Loading().Initialized() ? 500 : 6000);
        for (int i = 0; i < budget && (i == 0 || std::chrono::steady_clock::now() < deadline); i++) {
            int dimension = 0, cx = 0, cz = 0, firstY = 0, count = 0;
            {
                std::unique_lock lk(requestMutex, std::try_to_lock);
                if (!lk.owns_lock())
                    break;
                const size_t allowance =
                    session::SubChunkRequestAllowance(inflight.size(), game.Loading().Initialized());
                if (allowance == 0)
                    break;
                const bool farOk = game.NetLevel().lodOnlyCount.load() < 1500;
                reqQueue.setCenter(game.Loading().viewCenterChunk[0], game.Loading().viewCenterChunk[1]);
                reqQueueFar.setCenter(game.Loading().viewCenterChunk[0], game.Loading().viewCenterChunk[1]);
                const auto discardStale = [&](bedrock::ChunkPipeline::NearestQueue& q) {
                    while (!q.empty() && (!requestedSlots.contains(q.front()) || inflight.contains(q.front())))
                        q.pop();
                };
                discardStale(reqQueue);
                discardStale(reqQueueFar);
                bedrock::ChunkPipeline::NearestQueue& queue = !reqQueue.empty() ? reqQueue : reqQueueFar;
                if (queue.empty() || (&queue == &reqQueueFar && !farOk))
                    break;
                auto key = queue.front();
                dimension = key.dimension;
                cx = key.x;
                firstY = key.y;
                cz = key.z;
                const int limit = static_cast<int>(std::min(kMaxBatch, allowance));
                while (!queue.empty() && count < limit) {
                    const auto k = queue.front();
                    if (k.dimension != dimension || k.x != cx || k.z != cz || k.y != int64_t(firstY) + count)
                        break;
                    queue.pop();
                    if (!requestedSlots.contains(k) || inflight.contains(k))
                        break;
                    inflight[k] = now;
                    ++count;
                }
            }
            if (count == 0)
                continue;
            SubchunkRequestPacket req;
            req.requests.reserve(static_cast<size_t>(count));
            req.dimension = dimension;
            req.origin = {cx, 0, cz};
            for (int i = 0; i < count; i++)
                req.requests.push_back({0, static_cast<int8_t>(firstY + i), 0});
            if (!game.Send(req)) {
                std::lock_guard lock(requestMutex);
                for (int j = 0; j < count; ++j) {
                    const auto key = bedrock::SubChunkQueue::Key{dimension, cx, firstY + j, cz};
                    inflight.erase(key);
                    if (requestedSlots.contains(key))
                        reqQueue.push(key);
                }
                break;
            }
            requestsSent += count;
        }
        LogChunkStats();
    }

    void bedrock::ChunkPipeline::LogChunkStats() {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastStatLog < std::chrono::seconds(3))
            return;
        Counters seen;
        size_t pending, distant, active;
        {
            std::unique_lock commitLock(commitMutex, std::try_to_lock);
            if (!commitLock.owns_lock())
                return;
            std::unique_lock lock(requestMutex, std::try_to_lock);
            if (!lock.owns_lock())
                return;
            seen = counters;
            pending = reqQueue.size();
            distant = reqQueueFar.size();
            active = inflight.size();
        }
        lastStatLog = now;
        if (seen.levelChunks == 0 && requestsSent == 0)
            return;
        Log("chunk",
            "stats: levelChunks={} requestsSent={} replies={} subChunksApplied={} "
            "results[0..6,other]={},{},{},{},{},{},{},{} queued={}+{} lodOnly={} inflight={} blocksKnown={} blobs hit={} miss={} wire={}KB",
            seen.levelChunks, requestsSent, seen.subChunkReplies, subChunksApplied.load(), seen.results[0],
            seen.results[1], seen.results[2], seen.results[3], seen.results[4], seen.results[5],
            seen.results[6], seen.results[7], pending, distant, game.NetLevel().lodOnlyCount.load(), active,
            game.Palette().Registry().Size(), statBlobHit.load(), statBlobMiss.load(),
            game.Stats().rxWireBytes / 1024);
    }

}
