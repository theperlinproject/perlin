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
    void bedrock::ChunkPipeline::QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count,
                                                       bool distant) {
        bool idle = false;
        {
            std::lock_guard<std::mutex> lk(game.loadProgress.reqMutex);
            for (int i = 0; i < count; i++) {
                auto key = std::make_tuple(dim, cx, firstSubY + i, cz);
                if (!requestedSlots.insert(key).second)
                    continue;
                colPending[{cx, cz}]++;
                retries.erase(key);
                (distant ? reqQueueFar : reqQueue).push(key);
            }
            idle = colPending.find({cx, cz}) == colPending.end();
        }
        if (idle)
            game.netLevel.MarkComplete(cx, cz);
    }

    void bedrock::ChunkPipeline::Reload() {
        std::lock_guard commitLock(commitMutex);
        loadOrder.Synchronize(game.netLevel.IngestGeneration());
        std::vector<std::pair<ChunkPos, bedrock::ChunkPipeline::ColumnInfo>> cols;
        {
            std::lock_guard<std::mutex> lk(game.loadProgress.reqMutex);
            for (const auto& [pos, info] : columns)
                cols.emplace_back(
                    pos, bedrock::ChunkPipeline::ColumnInfo{info.dim, info.firstSubY, info.slots, {}});
            ClearRequests();
        }
        for (const auto& [pos, info] : cols) {
            if (info.dim != game.worldState.dimensionId)
                continue;
            const bool distant =
                std::max(std::abs(pos.x - game.loadProgress.viewCenterChunk[0]),
                         std::abs(pos.z - game.loadProgress.viewCenterChunk[1])) > nearRadius;
            if (distant) {
                const int take = std::min(info.slots, 3);
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY + info.slots - take, take, true);
            } else {
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots);
            }
        }
        game.netLevel.MarkAllDirty();
        Log("chunk", "reload requested for {} columns", cols.size());
    }

    void bedrock::ChunkPipeline::DropSlot(const std::tuple<int, int, int, int>& key,
                                          std::vector<std::pair<int, int>>& completed) {
        if (requestedSlots.erase(key) == 0)
            return;
        const std::pair<int, int> column{std::get<1>(key), std::get<3>(key)};
        const auto it = colPending.find(column);
        if (it != colPending.end() && --it->second <= 0) {
            colPending.erase(it);
            completed.push_back(column);
        }
    }

    void bedrock::ChunkPipeline::FinishColumns(const std::vector<std::pair<int, int>>& finished) {
        for (const auto& column : finished)
            game.netLevel.MarkComplete(column.first, column.second);
    }

    void bedrock::ChunkPipeline::CompleteRequest(const std::tuple<int, int, int, int>& key, bool retry) {
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(game.loadProgress.reqMutex);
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
        std::lock_guard<std::mutex> lk(game.loadProgress.reqMutex);
        return static_cast<int>(reqQueue.size());
    }

    void bedrock::ChunkPipeline::FillUnstreamedColumns() {
        auto& loading = game.loadProgress;
        auto& world = game.worldState;

        std::lock_guard commitLock(commitMutex);
        loadOrder.Synchronize(game.netLevel.IngestGeneration());
        const auto now = std::chrono::steady_clock::now();
        if (now - loading.lastFill < std::chrono::milliseconds(750))
            return;
        if (static_cast<int64_t>(Level::NowMs()) - loading.lastColumnMs.load() < 1500 ||
            loading.lastColumnMs.load() == 0)
            return;
        loading.lastFill = now;
        const int cx = loading.viewCenterChunk[0], cz = loading.viewCenterChunk[1];
        int radius = loading.chunkRadius;
        if (const int granted = loading.grantedRadius.load(); granted > 0)
            radius = std::min(radius, granted);
        if (loading.viewRadiusChunks > 0)
            radius = std::min(radius, loading.viewRadiusChunks);
        const DimensionInfo& dim = ChunkCodec::Dimension(world.dimensionId);
        constexpr size_t kPerScan = 48;
        std::vector<ChunkPos> missing;
        {
            std::lock_guard<std::mutex> lk(loading.reqMutex);
            for (int ring = 0; ring <= radius && missing.size() < kPerScan; ring++) {
                for (int dx = -ring; dx <= ring && missing.size() < kPerScan; dx++) {
                    for (int dz = -ring; dz <= ring && missing.size() < kPerScan; dz++) {
                        if (std::max(std::abs(dx), std::abs(dz)) != ring ||
                            dx * dx + dz * dz > radius * radius)
                            continue;
                        if (!loading.seenColumns.contains({cx + dx, cz + dz}))
                            missing.push_back({cx + dx, cz + dz});
                    }
                }
            }
        }
        if (missing.empty())
            return;
        for (const ChunkPos& p : missing) {
            const bool distant = std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > nearRadius;
            game.netLevel.EnsureChunk(p.x, p.z, true, distant);
            {
                std::lock_guard<std::mutex> lk(loading.reqMutex);
                loading.seenColumns.insert({p.x, p.z});
                ColumnInfo& c = columns[p];
                c.dim = world.dimensionId;
                c.firstSubY = dim.MinSubChunk();
                c.slots = dim.slots;
            }
            if (distant) {
                QueueSubChunkRequests(world.dimensionId, p.x, p.z, dim.MinSubChunk() + 6, 8, true);
            } else {
                QueueSubChunkRequests(world.dimensionId, p.x, p.z, dim.MinSubChunk(), dim.slots, false);
            }
        }
        loading.statFilled += missing.size();
        static int logged = 0;
        if (logged++ < 8)
            Log("chunk",
                "client-side generation: requesting {} columns the server did not stream ({} so far, radius "
                "{})",
                missing.size(), loading.statFilled, radius);
    }

    void bedrock::ChunkPipeline::UpdateColumnLod() {
        auto& loading = game.loadProgress;

        const int cx = loading.viewCenterChunk[0], cz = loading.viewCenterChunk[1];
        if (cx == lodScanCentre[0] && cz == lodScanCentre[1] && nearRadius == lodScanRadius)
            return;
        std::lock_guard commitLock(commitMutex);
        loadOrder.Synchronize(game.netLevel.IngestGeneration());
        lodScanRadius = nearRadius;
        lodScanCentre[0] = cx;
        lodScanCentre[1] = cz;
        std::vector<ChunkPos> candidates, demote;
        std::unordered_set<ChunkPos, ChunkPosHash> recoverable;
        {
            std::lock_guard<std::mutex> lk(loading.reqMutex);
            // Inline (server-supplied) columns are not recoverable LOD work.
            // When there are none, the full level walk below cannot demote
            // anything and there are no promotion candidates.
            if (columns.empty())
                return;
            recoverable.reserve(columns.size());
            for (const auto& entry : columns) {
                recoverable.insert(entry.first);
                if (std::max(std::abs(entry.first.x - cx), std::abs(entry.first.z - cz)) <= nearRadius)
                    candidates.push_back(entry.first);
            }
        }
        {
            std::lock_guard<std::mutex> lk(game.netLevel.mutex);
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                            [&](const ChunkPos& p) {
                                                const auto found = game.netLevel.chunks.find(p);
                                                return found != game.netLevel.chunks.end() &&
                                                       !found->second.lodOnly;
                                            }),
                             candidates.end());
            for (const auto& entry : game.netLevel.chunks) {
                const ChunkPos& p = entry.first;
                if (!entry.second.lodOnly && recoverable.contains(p) &&
                    std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > nearRadius + 3)
                    demote.push_back(p);
            }
        }
        std::vector<std::pair<ChunkPos, ColumnInfo>> promote;
        {
            std::lock_guard<std::mutex> lk(loading.reqMutex);
            for (const ChunkPos& p : candidates)
                if (const auto found = columns.find(p); found != columns.end())
                    promote.emplace_back(p, found->second);
        }
        for (const ChunkPos& p : demote) {
            game.netLevel.RemoveChunk(p.x, p.z);
            game.blockEntities.RemoveChunk(p.x, p.z);
            game.NoteModChunk(false, p.x, p.z);
        }
        if (!demote.empty()) {
            std::lock_guard<std::mutex> lk(loading.reqMutex);
            const std::unordered_set<ChunkPos, ChunkPosHash> discarded(demote.begin(), demote.end());
            ForgetColumnRequestsIf([&](const ChunkPos& p) {
                return discarded.contains(p);
            });
        }
        for (const auto& [pos, info] : promote) {
            if (info.slots <= 0)
                continue;
            if (!game.netLevel.PromoteLodOnly(pos.x, pos.z)) {
                game.netLevel.EnsureChunk(pos.x, pos.z, true, false);
                std::lock_guard<std::mutex> lk(loading.reqMutex);
                loading.seenColumns.insert({pos.x, pos.z});
            }
            ApplyBiomeColumn(pos.x, pos.z, info.biomes);
            QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots, false);
        }
    }

    void bedrock::ChunkPipeline::PumpRequests(int budget) {
        constexpr size_t kMaxBatch = 32;
        RetryBlobWaits();
        auto now = std::chrono::steady_clock::now();
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(game.loadProgress.reqMutex);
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
        const auto deadline = now + std::chrono::milliseconds(game.loadProgress.Initialized() ? 2 : 6);
        for (int i = 0; i < budget && (i == 0 || std::chrono::steady_clock::now() < deadline); i++) {
            int dimension = 0, cx = 0, cz = 0, firstY = 0, count = 0;
            {
                std::lock_guard<std::mutex> lk(game.loadProgress.reqMutex);
                const bool farOk = game.netLevel.lodOnlyCount.load() < 1500 && inflight.size() < 3000;
                reqQueue.SetCenter(game.loadProgress.viewCenterChunk[0],
                                   game.loadProgress.viewCenterChunk[1]);
                reqQueueFar.SetCenter(game.loadProgress.viewCenterChunk[0],
                                      game.loadProgress.viewCenterChunk[1]);
                const auto discardStale = [&](bedrock::ChunkPipeline::NearestQueue& q) {
                    while (!q.empty() && !requestedSlots.contains(q.front()))
                        q.pop();
                };
                discardStale(reqQueue);
                discardStale(reqQueueFar);
                bedrock::ChunkPipeline::NearestQueue& queue = !reqQueue.empty() ? reqQueue : reqQueueFar;
                if (queue.empty() || (&queue == &reqQueueFar && !farOk))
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
                    if (!requestedSlots.contains(k))
                        continue;
                    ys[used++] = std::get<2>(k);
                    inflight[k] = now;
                }
                count = static_cast<int>(used);
                for (size_t j = 1; j < used; j++) {
                    if (ys[j] != ys[j - 1] + 1) {
                        for (size_t k = j; k < used; k++) {
                            auto rk = std::make_tuple(dimension, cx, ys[k], cz);
                            inflight.erase(rk);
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
            game.Send(req);
            game.loadProgress.statRequestsSent += count;
        }
        LogChunkStats();
    }

    void bedrock::ChunkPipeline::LogChunkStats() {
        auto& loading = game.loadProgress;

        auto now = std::chrono::steady_clock::now();
        if (now - loading.lastStatLog < std::chrono::seconds(3))
            return;
        loading.lastStatLog = now;
        if (loading.statLevelChunks == 0 && loading.statRequestsSent == 0)
            return;
        Log("chunk",
            "stats: levelChunks={} requestsSent={} replies={} subChunksApplied={} failed={} "
            "results[0..6,other]={},{},{},{},{},{},{},{} queued={}+{} lodOnly={} inflight={} blocksKnown={} blobs hit={} miss={} wire={}KB",
            loading.statLevelChunks, loading.statRequestsSent, loading.statSubChunkReplies,
            loading.statSubChunksApplied.load(), loading.statSubChunksFailed, loading.statResult[0],
            loading.statResult[1], loading.statResult[2], loading.statResult[3], loading.statResult[4],
            loading.statResult[5], loading.statResult[6], loading.statResult[7], reqQueue.size(),
            reqQueueFar.size(), game.netLevel.lodOnlyCount.load(), inflight.size(), game.blockPalette.Count(),
            statBlobHit.load(), statBlobMiss.load(), game.networkStats.rxWireBytes.load() / 1024);
    }

}
