#include "client/systems/multiplayer/GameSession.hpp"
#include "util/Log.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <unordered_set>

namespace perlin {
    using proto::SubchunkRequestPacket;
    void GameSession::QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count, bool distant) {
        bool idle = false;
        {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            for (int i = 0; i < count; i++) {
                auto key = std::make_tuple(dim, cx, firstSubY + i, cz);
                if (!chunkPipeline.requestedSlots.insert(key).second)
                    continue;
                chunkPipeline.colPending[{cx, cz}]++;
                chunkPipeline.retries.erase(key);
                (distant ? chunkPipeline.reqQueueFar : chunkPipeline.reqQueue).push(key);
            }
            idle = chunkPipeline.colPending.find({cx, cz}) == chunkPipeline.colPending.end();
        }
        if (idle)
            netLevel.MarkComplete(cx, cz);
    }

    void GameSession::ReloadChunks() {
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        std::vector<std::pair<ChunkPos, ColumnInfo>> cols;
        {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            for (const auto& [pos, info] : chunkPipeline.columns)
                cols.emplace_back(pos, ColumnInfo{info.dim, info.firstSubY, info.slots, {}});
            chunkPipeline.ClearRequests();
        }
        for (const auto& [pos, info] : cols) {
            if (info.dim != worldState.dimensionId)
                continue;
            const bool distant =
                std::max(std::abs(pos.x - loadProgress.viewCenterChunk[0]),
                         std::abs(pos.z - loadProgress.viewCenterChunk[1])) > chunkPipeline.nearRadius;
            if (distant) {
                const int take = std::min(info.slots, 3);
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY + info.slots - take, take, true);
            } else {
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots);
            }
        }
        netLevel.MarkAllDirty();
        Log("chunk", "reload requested for {} columns", cols.size());
    }

    void GameSession::DropSlot(const std::tuple<int, int, int, int>& key,
                               std::vector<std::pair<int, int>>& completed) {
        if (chunkPipeline.requestedSlots.erase(key) == 0)
            return;
        const std::pair<int, int> column{std::get<1>(key), std::get<3>(key)};
        const auto it = chunkPipeline.colPending.find(column);
        if (it != chunkPipeline.colPending.end() && --it->second <= 0) {
            chunkPipeline.colPending.erase(it);
            completed.push_back(column);
        }
    }

    void GameSession::FinishColumns(const std::vector<std::pair<int, int>>& finished) {
        for (const auto& column : finished)
            netLevel.MarkComplete(column.first, column.second);
    }

    bool GameSession::ColumnSettled(int cx, int cz) const {
        std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(loadProgress.reqMutex));
        if (IsJava())
            return netLevel.ColumnReady(cx, cz);
        if (!loadProgress.seenColumns.contains({cx, cz}))
            return false;
        return chunkPipeline.colPending.find({cx, cz}) == chunkPipeline.colPending.end();
    }

    void GameSession::CompleteRequest(const std::tuple<int, int, int, int>& key, bool retry) {
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            chunkPipeline.inflight.erase(key);
            if (retry && chunkPipeline.requestedSlots.contains(key) &&
                ++chunkPipeline.retries[key] <= bedrock::ChunkPipeline::kMaxSubChunkRetries) {
                chunkPipeline.reqQueue.push(key);
                return;
            }
            chunkPipeline.retries.erase(key);
            DropSlot(key, completed);
        }
        FinishColumns(completed);
    }

    int GameSession::PendingSubChunkRequests() const {
        std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(loadProgress.reqMutex));
        return static_cast<int>(chunkPipeline.reqQueue.size());
    }

    void GameSession::FillUnstreamedColumns() {
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        const auto now = std::chrono::steady_clock::now();
        if (now - loadProgress.lastFill < std::chrono::milliseconds(750))
            return;
        if (static_cast<int64_t>(Level::NowMs()) - loadProgress.lastColumnMs.load() < 1500 ||
            loadProgress.lastColumnMs.load() == 0)
            return;
        loadProgress.lastFill = now;
        const int cx = loadProgress.viewCenterChunk[0], cz = loadProgress.viewCenterChunk[1];
        int radius = loadProgress.chunkRadius;
        if (const int granted = loadProgress.grantedRadius.load(); granted > 0)
            radius = std::min(radius, granted);
        if (loadProgress.viewRadiusChunks > 0)
            radius = std::min(radius, loadProgress.viewRadiusChunks);
        const DimensionInfo& dim = ChunkCodec::Dimension(worldState.dimensionId);
        constexpr size_t kPerScan = 48;
        std::vector<ChunkPos> missing;
        {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            for (int ring = 0; ring <= radius && missing.size() < kPerScan; ring++) {
                for (int dx = -ring; dx <= ring && missing.size() < kPerScan; dx++) {
                    for (int dz = -ring; dz <= ring && missing.size() < kPerScan; dz++) {
                        if (std::max(std::abs(dx), std::abs(dz)) != ring ||
                            dx * dx + dz * dz > radius * radius)
                            continue;
                        if (!loadProgress.seenColumns.contains({cx + dx, cz + dz}))
                            missing.push_back({cx + dx, cz + dz});
                    }
                }
            }
        }
        if (missing.empty())
            return;
        for (const ChunkPos& p : missing) {
            const bool distant = std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > chunkPipeline.nearRadius;
            netLevel.EnsureChunk(p.x, p.z, true, distant);
            {
                std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
                loadProgress.seenColumns.insert({p.x, p.z});
                ColumnInfo& c = chunkPipeline.columns[p];
                c.dim = worldState.dimensionId;
                c.firstSubY = dim.MinSubChunk();
                c.slots = dim.slots;
            }
            if (distant) {
                QueueSubChunkRequests(worldState.dimensionId, p.x, p.z, dim.MinSubChunk() + 6, 8, true);
            } else {
                QueueSubChunkRequests(worldState.dimensionId, p.x, p.z, dim.MinSubChunk(), dim.slots, false);
            }
        }
        loadProgress.statFilled += missing.size();
        static int logged = 0;
        if (logged++ < 8)
            Log("chunk",
                "client-side generation: requesting {} columns the server did not stream ({} so far, radius "
                "{})",
                missing.size(), loadProgress.statFilled, radius);
    }

    void GameSession::UpdateColumnLod() {
        const int cx = loadProgress.viewCenterChunk[0], cz = loadProgress.viewCenterChunk[1];
        if (cx == chunkPipeline.lodScanCentre[0] && cz == chunkPipeline.lodScanCentre[1] &&
            chunkPipeline.nearRadius == chunkPipeline.lodScanRadius)
            return;
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        chunkPipeline.lodScanRadius = chunkPipeline.nearRadius;
        chunkPipeline.lodScanCentre[0] = cx;
        chunkPipeline.lodScanCentre[1] = cz;
        std::vector<ChunkPos> candidates, demote;
        std::unordered_set<ChunkPos, ChunkPosHash> recoverable;
        {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            // Inline (server-supplied) columns are not recoverable LOD work.
            // When there are none, the full level walk below cannot demote
            // anything and there are no promotion candidates.
            if (chunkPipeline.columns.empty())
                return;
            recoverable.reserve(chunkPipeline.columns.size());
            for (const auto& entry : chunkPipeline.columns) {
                recoverable.insert(entry.first);
                if (std::max(std::abs(entry.first.x - cx), std::abs(entry.first.z - cz)) <=
                    chunkPipeline.nearRadius)
                    candidates.push_back(entry.first);
            }
        }
        {
            std::lock_guard<std::mutex> lk(netLevel.mutex);
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                            [&](const ChunkPos& p) {
                                                const auto found = netLevel.chunks.find(p);
                                                return found != netLevel.chunks.end() &&
                                                       !found->second.lodOnly;
                                            }),
                             candidates.end());
            for (const auto& entry : netLevel.chunks) {
                const ChunkPos& p = entry.first;
                if (!entry.second.lodOnly && recoverable.contains(p) &&
                    std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > chunkPipeline.nearRadius + 3)
                    demote.push_back(p);
            }
        }
        std::vector<std::pair<ChunkPos, ColumnInfo>> promote;
        {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            for (const ChunkPos& p : candidates)
                if (const auto found = chunkPipeline.columns.find(p); found != chunkPipeline.columns.end())
                    promote.emplace_back(p, found->second);
        }
        for (const ChunkPos& p : demote) {
            netLevel.RemoveChunk(p.x, p.z);
            blockEntities.RemoveChunk(p.x, p.z);
            NoteModChunk(false, p.x, p.z);
        }
        if (!demote.empty()) {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            const std::unordered_set<ChunkPos, ChunkPosHash> discarded(demote.begin(), demote.end());
            ForgetColumnRequestsIf([&](const ChunkPos& p) {
                return discarded.contains(p);
            });
        }
        for (const auto& [pos, info] : promote) {
            if (info.slots <= 0)
                continue;
            if (!netLevel.PromoteLodOnly(pos.x, pos.z)) {
                netLevel.EnsureChunk(pos.x, pos.z, true, false);
                std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
                loadProgress.seenColumns.insert({pos.x, pos.z});
            }
            ApplyBiomeColumn(pos.x, pos.z, info.biomes);
            QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots, false);
        }
    }

    void GameSession::PumpRequests(int budget) {
        constexpr size_t kMaxBatch = 32;
        RetryBlobWaits();
        auto now = std::chrono::steady_clock::now();
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
            for (auto it = chunkPipeline.inflight.begin(); it != chunkPipeline.inflight.end();) {
                if (now - it->second < std::chrono::seconds(5)) {
                    ++it;
                    continue;
                }
                auto key = it->first;
                it = chunkPipeline.inflight.erase(it);
                if (chunkPipeline.requestedSlots.contains(key) &&
                    ++chunkPipeline.retries[key] <= bedrock::ChunkPipeline::kMaxSubChunkRetries) {
                    chunkPipeline.reqQueue.push(key);
                } else {
                    chunkPipeline.retries.erase(key);
                    DropSlot(key, completed);
                }
            }
        }
        FinishColumns(completed);
        const auto deadline = now + std::chrono::milliseconds(Initialized() ? 2 : 6);
        for (int i = 0; i < budget && (i == 0 || std::chrono::steady_clock::now() < deadline); i++) {
            int dimension = 0, cx = 0, cz = 0, firstY = 0, count = 0;
            {
                std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
                const bool farOk =
                    netLevel.lodOnlyCount.load() < 1500 && chunkPipeline.inflight.size() < 3000;
                chunkPipeline.reqQueue.SetCenter(loadProgress.viewCenterChunk[0],
                                                 loadProgress.viewCenterChunk[1]);
                chunkPipeline.reqQueueFar.SetCenter(loadProgress.viewCenterChunk[0],
                                                    loadProgress.viewCenterChunk[1]);
                const auto discardStale = [&](NearestQueue& q) {
                    while (!q.empty() && !chunkPipeline.requestedSlots.contains(q.front()))
                        q.pop();
                };
                discardStale(chunkPipeline.reqQueue);
                discardStale(chunkPipeline.reqQueueFar);
                NearestQueue& queue =
                    !chunkPipeline.reqQueue.empty() ? chunkPipeline.reqQueue : chunkPipeline.reqQueueFar;
                if (queue.empty() || (&queue == &chunkPipeline.reqQueueFar && !farOk))
                    break;
                auto key = queue.front();
                dimension = std::get<0>(key);
                cx = std::get<1>(key);
                firstY = std::get<2>(key);
                cz = std::get<3>(key);
                std::array<int, kMaxBatch> ys{};
                size_t used = 0;
                while (!queue.empty() && used < kMaxBatch) {
                    auto k = queue.front();
                    if (std::get<0>(k) != dimension || std::get<1>(k) != cx || std::get<3>(k) != cz)
                        break;
                    queue.pop();
                    if (!chunkPipeline.requestedSlots.contains(k))
                        continue;
                    ys[used++] = std::get<2>(k);
                    chunkPipeline.inflight[k] = now;
                }
                count = static_cast<int>(used);
                for (size_t j = 1; j < used; j++) {
                    if (ys[j] != ys[j - 1] + 1) {
                        for (size_t k = j; k < used; k++) {
                            auto rk = std::make_tuple(dimension, cx, ys[k], cz);
                            chunkPipeline.inflight.erase(rk);
                            queue.push(rk);
                        }
                        count = static_cast<int>(j);
                        break;
                    }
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
            Send(req);
            loadProgress.statRequestsSent += count;
        }
        LogChunkStats();
    }

    void GameSession::LogChunkStats() {
        auto now = std::chrono::steady_clock::now();
        if (now - loadProgress.lastStatLog < std::chrono::seconds(3))
            return;
        loadProgress.lastStatLog = now;
        if (loadProgress.statLevelChunks == 0 && loadProgress.statRequestsSent == 0)
            return;
        Log("chunk",
            "stats: levelChunks={} requestsSent={} replies={} subChunksApplied={} failed={} "
            "results[0..6,other]={},{},{},{},{},{},{},{} queued={}+{} lodOnly={} inflight={} blocksKnown={} blobs hit={} miss={} wire={}KB",
            loadProgress.statLevelChunks, loadProgress.statRequestsSent, loadProgress.statSubChunkReplies,
            loadProgress.statSubChunksApplied.load(), loadProgress.statSubChunksFailed,
            loadProgress.statResult[0], loadProgress.statResult[1], loadProgress.statResult[2],
            loadProgress.statResult[3], loadProgress.statResult[4], loadProgress.statResult[5],
            loadProgress.statResult[6], loadProgress.statResult[7], chunkPipeline.reqQueue.size(),
            chunkPipeline.reqQueueFar.size(), netLevel.lodOnlyCount.load(), chunkPipeline.inflight.size(),
            blockPalette.Count(), chunkPipeline.statBlobHit.load(), chunkPipeline.statBlobMiss.load(),
            networkStats.rxWireBytes.load() / 1024);
    }

}
