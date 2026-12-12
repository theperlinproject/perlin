#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "util/Log.hpp"
#include "util/ThreadPool.hpp"
#include "world/level/chunk/ChunkBounds.hpp"
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_set>

namespace perlin {
    namespace {
        thread_local const Level* chunkDispatchLevel = nullptr;
        thread_local uint64_t chunkDispatchGeneration = 0;

        class ChunkDispatchScope {
        public:
            ChunkDispatchScope(const Level& level, uint64_t generation)
                : previousLevel(chunkDispatchLevel), previousGeneration(chunkDispatchGeneration) {
                chunkDispatchLevel = &level;
                chunkDispatchGeneration = generation;
            }
            ~ChunkDispatchScope() {
                chunkDispatchLevel = previousLevel;
                chunkDispatchGeneration = previousGeneration;
            }

        private:
            const Level* previousLevel;
            uint64_t previousGeneration;
        };

    }

    uint64_t bedrock::ChunkPipeline::ReceivedGeneration(const Level& level) {
        return chunkDispatchLevel == &level ? chunkDispatchGeneration : level.IngestGeneration();
    }

    void bedrock::ChunkPipeline::Start() {
        if (thread.joinable())
            return;
        {
            std::lock_guard lock(mutex);
            stop = false;
        }
        if (!decodePool)
            decodePool = std::make_unique<ThreadPool>(
                WorkerOverride(std::getenv("PERLIN_DECODE_THREADS"), DefaultRenderWorkers().decode, 0, 32),
                true, "perlin-decode");
        thread = std::thread([this] {
            NameThisThread("perlin-chunknet");
            Run();
        });
    }

    void bedrock::ChunkPipeline::Stop() {
        {
            std::lock_guard<std::mutex> lk(mutex);
            stop = true;
            CancelQueuedWorkLocked();
        }
        cv.notify_all();
        completionCv.notify_all();
        if (thread.joinable())
            thread.join();
        // A subsequent start must get live workers, not a stopped pool.
        if (decodePool)
            decodePool->Stop();
        decodePool.reset();
    }

    void bedrock::ChunkPipeline::Enqueue(const Level& level, uint32_t id, const std::vector<uint8_t>& body,
                                         const net::context::Settings& codec) {
        {
            std::lock_guard lock(mutex);
            if (stop)
                return;
            in.push_back({id, body, codec, ReceivedGeneration(level), ++submitted, cancellation});
            queuedBytes += body.size();
        }
        cv.notify_one();
    }

    void bedrock::ChunkPipeline::Run() {
        std::deque<ChunkPacket> batch;
        while (TakeBatch(batch)) {
            for (auto& packet : batch) {
                if (IsCurrent(packet) && !game.Cancelled() &&
                    packet.generation == game.netLevel.IngestGeneration()) {
                    const ChunkDispatchScope chunkScope(game.netLevel, packet.generation);
                    const net::context::ScopedSettings codecScope(packet.codec);
                    game.dispatcher.Dispatch(packet.id, packet.body.data(), packet.body.size());
                }
                Finish(packet);
            }
            batch.clear();
        }
    }

    void bedrock::ChunkPipeline::PruneChunks(int centerX, int centerZ, int radius) {
        std::lock_guard commitLock(commitMutex);
        loadOrder.Synchronize(game.netLevel.IngestGeneration());
        auto outside = [&](const ChunkPos& p) {
            return ChunkBounds::Outside(p.x, p.z, centerX, centerZ, radius);
        };
        std::vector<ChunkPos> loaded;
        game.netLevel.CollectOutsideChunks(centerX, centerZ, radius, loaded);
        for (const ChunkPos& p : loaded) {
            game.netLevel.RemoveChunk(p.x, p.z);
            game.blockEntities.RemoveChunk(p.x, p.z);
            game.NoteModChunk(false, p.x, p.z);
        }
        std::lock_guard<std::mutex> lk(game.loadProgress.reqMutex);
        // A publisher radius reduction can remove tens of thousands of
        // columns. Sweep each request container once, not once per column.
        std::erase_if(columns, [&](const auto& entry) {
            return outside(entry.first);
        });
        game.loadProgress.seenColumns.EraseOutside(centerX, centerZ, radius);
        loadOrder.ForgetOutside(centerX, centerZ, radius);
        ForgetColumnRequestsIf(outside, false);
    }

    // Caller holds both chunkCommitMutex and reqMutex. Keep load tickets and
    // actual queued requests in sync; erased requestedSlots alone did not stop
    // the nearest queues from sending stale subchunk requests.
    void bedrock::ChunkPipeline::ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                                        bool forgetLoadOrder) {
        if (forgetLoadOrder)
            loadOrder.ForgetColumnsIf(discard);
        std::erase_if(changes, [&](const auto& entry) {
            return discard(entry.first);
        });
        const auto inColumn = [&](const std::tuple<int, int, int, int>& key) {
            return discard({std::get<1>(key), std::get<3>(key)});
        };
        std::erase_if(inflight, [&](const auto& entry) {
            return inColumn(entry.first);
        });
        std::erase_if(retries, [&](const auto& entry) {
            return inColumn(entry.first);
        });
        std::erase_if(requestedSlots, inColumn);
        reqQueue.EraseIf(inColumn);
        reqQueueFar.EraseIf(inColumn);
        std::erase_if(colPending, [&](const auto& entry) {
            return discard({entry.first.first, entry.first.second});
        });
    }

    // The commit lock excludes publication of chunks decoded for the previous level.
    void bedrock::ChunkPipeline::ResetTracking() {
        loadOrder.Synchronize(game.netLevel.IngestGeneration());
        changes.clear();
    }
}
