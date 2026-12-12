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
    using proto::LevelChunkPacket;
    using proto::SubchunkPacket;
    using proto::ClientCacheMissResponsePacket;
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
    void GameSession::StartChunkWorker() {
        if (chunkPipeline.thread.joinable())
            return;
        {
            std::lock_guard lock(chunkPipeline.mutex);
            chunkPipeline.stop = false;
        }
        if (!chunkPipeline.decodePool)
            chunkPipeline.decodePool = std::make_unique<ThreadPool>(
                WorkerOverride(std::getenv("PERLIN_DECODE_THREADS"), DefaultRenderWorkers().decode, 0, 32),
                true, "perlin-decode");
        chunkPipeline.thread = std::thread([this] {
            NameThisThread("perlin-chunknet");
            ChunkWorkerMain();
        });
    }

    void GameSession::StopChunkWorker() {
        {
            std::lock_guard<std::mutex> lk(chunkPipeline.mutex);
            chunkPipeline.stop = true;
            chunkPipeline.CancelQueuedWorkLocked();
        }
        chunkPipeline.cv.notify_all();
        chunkPipeline.completionCv.notify_all();
        if (chunkPipeline.thread.joinable())
            chunkPipeline.thread.join();
        // A subsequent start must get live workers, not a stopped pool.
        if (chunkPipeline.decodePool)
            chunkPipeline.decodePool->Stop();
        chunkPipeline.decodePool.reset();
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

    void GameSession::ChunkWorkerMain() {
        std::deque<ChunkPacket> batch;
        while (chunkPipeline.TakeBatch(batch)) {
            for (auto& packet : batch) {
                if (chunkPipeline.IsCurrent(packet) && !Cancelled() &&
                    packet.generation == netLevel.IngestGeneration()) {
                    const ChunkDispatchScope chunkScope(netLevel, packet.generation);
                    const net::context::ScopedSettings codecScope(packet.codec);
                    dispatcher.Dispatch(packet.id, packet.body.data(), packet.body.size());
                }
                chunkPipeline.Finish(packet);
            }
            batch.clear();
        }
    }

    void GameSession::PruneChunks(int centerX, int centerZ, int radius) {
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        auto outside = [&](const ChunkPos& p) {
            return ChunkBounds::Outside(p.x, p.z, centerX, centerZ, radius);
        };
        std::vector<ChunkPos> loaded;
        netLevel.CollectOutsideChunks(centerX, centerZ, radius, loaded);
        for (const ChunkPos& p : loaded) {
            netLevel.RemoveChunk(p.x, p.z);
            blockEntities.RemoveChunk(p.x, p.z);
            NoteModChunk(false, p.x, p.z);
        }
        std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
        // A publisher radius reduction can remove tens of thousands of
        // columns. Sweep each request container once, not once per column.
        std::erase_if(chunkPipeline.columns, [&](const auto& entry) {
            return outside(entry.first);
        });
        loadProgress.seenColumns.EraseOutside(centerX, centerZ, radius);
        chunkPipeline.loadOrder.ForgetOutside(centerX, centerZ, radius);
        ForgetColumnRequestsIf(outside, false);
    }

    // Caller holds both chunkCommitMutex and reqMutex. Keep load tickets and
    // actual queued requests in sync; erased requestedSlots alone did not stop
    // the nearest queues from sending stale subchunk requests.
    void GameSession::ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                             bool forgetLoadOrder) {
        if (forgetLoadOrder)
            chunkPipeline.loadOrder.ForgetColumnsIf(discard);
        std::erase_if(chunkPipeline.changes, [&](const auto& entry) {
            return discard(entry.first);
        });
        const auto inColumn = [&](const std::tuple<int, int, int, int>& key) {
            return discard({std::get<1>(key), std::get<3>(key)});
        };
        std::erase_if(chunkPipeline.inflight, [&](const auto& entry) {
            return inColumn(entry.first);
        });
        std::erase_if(chunkPipeline.retries, [&](const auto& entry) {
            return inColumn(entry.first);
        });
        std::erase_if(chunkPipeline.requestedSlots, inColumn);
        chunkPipeline.reqQueue.EraseIf(inColumn);
        chunkPipeline.reqQueueFar.EraseIf(inColumn);
        std::erase_if(chunkPipeline.colPending, [&](const auto& entry) {
            return discard({entry.first.first, entry.first.second});
        });
    }

    void GameSession::OnGamePacket(uint32_t id, const std::vector<uint8_t>& body, bool injected) {
        if (Cancelled())
            return;
        const net::context::Settings codec = PacketCodecSettings();
        const net::context::ScopedSettings codecScope(codec);
        networkStats.ReceivedBedrockPacket(id, body.size());
        if (observers.onPacket)
            observers.onPacket(id, body);
        if (observers.tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(observers.tapMutex);
            if (observers.recordTap)
                observers.recordTap(injected ? 2 : 0, id, body);
        }
        if (observers.dropActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(observers.dropMutex);
            if (std::ranges::find(observers.dropped, id) != observers.dropped.end())
                return;
        }
        {
            static std::atomic<unsigned> dumped{0};
            const unsigned number = dumped.load(std::memory_order_relaxed);
            if (number < 12 && dumped.fetch_add(1, std::memory_order_relaxed) < 12) {
                static const char* hx = "0123456789abcdef";
                std::string h;
                for (size_t i = 0; i < body.size() && i < 64; i++) {
                    h += hx[body[i] >> 4];
                    h += hx[body[i] & 15];
                }
                Log("net", "packet #{} id {} len {} hex {}", number + 1, id, body.size(), h);
            }
        }
        {
            static std::set<uint32_t> seen;
            static std::mutex seenMutex;
            std::lock_guard lock(seenMutex);
            if (seen.insert(id).second)
                Log("net", "first {} (id {}, {} bytes)", PacketName(id), id, body.size());
        }

        packetlog::Record(false, id, body.data(), body.size());
        if (id == LevelChunkPacket::kId || id == SubchunkPacket::kId ||
            id == ClientCacheMissResponsePacket::kId || id == proto::UpdateBlockPacket::kId ||
            id == proto::UpdateBlockSyncedPacket::kId || id == proto::UpdateSubchunkBlocksPacket::kId ||
            id == proto::BlockEntityDataPacket::kId) {
            chunkPipeline.Enqueue(netLevel, id, body, codec);
            return;
        }
        bool worldRead = id == proto::ContainerOpenPacket::kId || id == proto::OpenSignPacket::kId;
        if (id == proto::LevelEventPacket::kId) {
            proto::LevelEventPacket event;
            net::ReadStream stream(body.data(), body.size());
            if (proto::Read(stream, event))
                worldRead = event.event == proto::LevelEventPacketEvent::BlockStartBreak ||
                            event.event == proto::LevelEventPacketEvent::BlockBreakSpeed ||
                            event.event == proto::LevelEventPacketEvent::BlockStopBreak;
        }
        if (worldRead) {
            const uint64_t generation = chunkPipeline.ReceivedGeneration(netLevel);
            const auto barrier = chunkPipeline.WaitForEarlierWork(netLevel, generation);
            if (barrier == bedrock::ChunkPipeline::BarrierResult::Cancelled)
                return;
            if (barrier == bedrock::ChunkPipeline::BarrierResult::Reentrant) {
                Log("chunk", "cancelled reentrant world-reading packet {} from the chunk worker",
                    PacketName(id));
                return;
            }
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            if (generation != netLevel.IngestGeneration())
                return;
            dispatcher.Dispatch(id, body.data(), body.size());
            return;
        }
        dispatcher.Dispatch(id, body.data(), body.size());
    }

}
