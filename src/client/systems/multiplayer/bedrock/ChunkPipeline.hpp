#pragma once

#include <condition_variable>
#include <thread>
#include <tuple>
#include <unordered_map>
#include "world/level/Level.hpp"
#include "world/level/chunk/ChunkLoadOrder.hpp"
#include "protocol/Packets.hpp"
#include "util/ThreadPool.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perlin {
    class GameSession;
    struct SubChunkData;
    struct MovementProtocolTestAccess;
    struct ChunkPipelineTestAccess;
}

namespace perlin::bedrock {
    struct ChunkPipeline {
        explicit ChunkPipeline(GameSession& game);
        void Reload();
        void PumpRequests(int budget);
        int PendingSubChunkRequests() const;

    private:
        friend class perlin::GameSession;
        friend struct perlin::MovementProtocolTestAccess;
        friend struct perlin::ChunkPipelineTestAccess;
        friend class Interactions;
        friend class Handlers;
        friend class Session;

        void PruneChunks(int centerChunkX, int centerChunkZ, int radiusChunks);
        struct DeferredChunkChanges {
            struct CellEdit {
                uint64_t revision = 0;
                uint16_t value = 0;
            };
            struct Section {
                std::unordered_map<uint16_t, CellEdit> cells;
                std::unordered_map<uint16_t, uint64_t> blockEntities;
            };
            Level::ChunkWriteTarget target;
            std::unordered_map<int, Section> sections;
        };
        struct ChunkLoadContext {
            ChunkLoadOrder::Ticket order;
            Level::ChunkWriteTarget target;
            std::shared_ptr<DeferredChunkChanges> changes;
        };
        struct PreparedSubChunk {
            int absY = 0;
            Chunk::PreparedSection storage;
        };
        std::thread thread;
        std::unique_ptr<ThreadPool> decodePool;
        std::mutex mutex;
        // Reset and final chunk/request/block-entity publication share this lock;
        // decoding and storage preparation never hold it.
        mutable std::mutex commitMutex;
        ChunkLoadOrder loadOrder;
        std::unordered_map<ChunkPos, std::weak_ptr<DeferredChunkChanges>, ChunkPosHash> changes;
        std::condition_variable cv;
        std::condition_variable completionCv;
        struct ChunkPacket {
            uint32_t id;
            std::vector<uint8_t> body;
            net::context::Settings codec;
            uint64_t generation = 0;
            uint64_t sequence = 0;
            uint64_t cancellation = 0;
        };
        enum class BarrierResult { Ready, Cancelled, Reentrant };

        static uint64_t ReceivedGeneration(const Level& level);
        void Enqueue(const Level& level, uint32_t id, const std::vector<uint8_t>& body,
                     const net::context::Settings& codec);
        bool TakeBatch(std::deque<ChunkPacket>& batch);
        bool IsCurrent(const ChunkPacket& packet);
        void Finish(ChunkPacket& packet);
        bool Backpressured();
        BarrierResult WaitForEarlierWork(const Level& level, uint64_t generation);
        void WaitUntilIdle();
        bool Idle();
        void CancelQueuedWorkLocked();
        void CancelQueuedWork();
        bool Rewind(Level& level, int64_t epoch);
        void ClearBlobWaits();
        // Both operations require the request lock. A reload retains the known columns.
        void ClearRequests();
        void ClearColumns();

        std::deque<ChunkPacket> in;
        size_t queuedBytes = 0, activeBytes = 0, activeCount = 0;
        bool stop = false;
        bool busy = false;
        uint64_t submitted = 0, completed = 0, cancellation = 0;
        uint32_t barrierWaiters = 0;
        std::thread::id workerId;

        std::set<std::tuple<int, int, int, int>> requestedSlots;
        class NearestQueue {
        public:
            using Key = std::tuple<int, int, int, int>;
            NearestQueue();
            NearestQueue(const NearestQueue&) = delete;
            NearestQueue& operator=(const NearestQueue&) = delete;
            void clear();
            void SetCenter(int x, int z);
            void push(const Key& k);
            bool empty() const;
            size_t size() const;
            Key front() const;
            void pop();
            template <class Pred> void EraseIf(Pred&& pred) {
                std::erase_if(set, pred);
            }

        private:
            struct Less {
                const NearestQueue* q;
                bool operator()(const Key& a, const Key& b) const;
            };
            int cx = 0, cz = 0;
            std::set<Key, Less> set;
        };
        NearestQueue reqQueue;
        NearestQueue reqQueueFar;
        struct ColumnInfo {
            int dim = 0, firstSubY = 0, slots = 0;
            std::vector<uint8_t> biomes;
        };
        std::unordered_map<ChunkPos, ColumnInfo, ChunkPosHash> columns;
        int nearRadius = 1 << 20;
        int lodScanCentre[2] = {INT32_MIN, INT32_MIN};
        int lodScanRadius = -1;
        std::map<std::tuple<int, int, int, int>, std::chrono::steady_clock::time_point> inflight;
        std::map<std::tuple<int, int, int, int>, int> retries;
        static constexpr int kMaxSubChunkRetries = 3;
        std::map<std::pair<int, int>, int> colPending;

        struct BlobWait {
            std::vector<uint64_t> hashes;
            std::vector<std::vector<uint8_t>> parts;
            std::vector<bool> filled;
            size_t missing = 0;
            std::optional<proto::LevelChunkPacket> column;
            std::tuple<int, int, int, int> slot{};
            ChunkLoadContext context;
            std::vector<uint8_t> tail;
            std::chrono::steady_clock::time_point askedAt;
            int asks = 0;
        };
        std::mutex blobMutex;
        uint64_t nextBlobWait = 0;
        std::unordered_map<uint64_t, BlobWait> blobWaits;
        std::unordered_map<uint64_t, std::vector<uint64_t>> blobWaiters;
        std::atomic<uint64_t> statBlobHit{0}, statBlobMiss{0};
        struct SubChunkBody {
            std::tuple<int, int, int, int> key{};
            ChunkLoadContext context;
            std::vector<uint8_t> owned;
            const std::vector<uint8_t>* borrowed = nullptr;
            bool allAir = false;
            bool hasData = true;
            bool retry = false;
            bool requireLatest = false;
            const std::vector<uint8_t>& Bytes() const;
        };

        void ParseBlockEntities(const uint8_t* data, size_t size, bool scan,
                                const ChunkLoadContext* context = nullptr);
        void HandleLevelChunk(const proto::LevelChunkPacket& packet,
                              std::optional<ChunkLoadContext> resumed = std::nullopt);
        void HandleSubChunk(const proto::SubchunkPacket& packet);
        void QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count, bool distant = false);
        void UpdateColumnLod();
        void FillUnstreamedColumns();
        bool PrepareSubChunk(int cx, int cz, int absSubY, const SubChunkData& sc, PreparedSubChunk& prepared);
        bool ChunkContextCurrent(const ChunkLoadContext& context, bool requireSlot) const;
        bool ChunkInputCurrent() const;
        void RecordChunkCellUpdate(int x, int y, int z, unsigned layer, uint16_t value);
        void RecordChunkBlockEntityUpdate(int x, int y, int z);
        std::shared_ptr<DeferredChunkChanges> ActiveChunkChanges(int x, int y, int z);
        void ApplyPendingChunkChanges(const ChunkLoadContext& context, PreparedSubChunk& prepared) const;
        bool HasNewerChunkBlockEntity(const ChunkLoadContext& context, int x, int y, int z) const;
        void ApplyBiomeColumn(int cx, int cz, const std::vector<uint8_t>& payload);
        void Run();
        void Start();
        void Stop();
        void ResetTracking();
        void ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                    bool forgetLoadOrder = true);
        void CompleteRequest(const std::tuple<int, int, int, int>& key, bool retry);
        void DropSlot(const std::tuple<int, int, int, int>& key, std::vector<std::pair<int, int>>& completed);
        void FinishColumns(const std::vector<std::pair<int, int>>& columns);
        void LogChunkStats();
        bool LoadBlobs(BlobWait& wait, std::vector<uint64_t>& missing, std::vector<uint64_t>& have);
        void SendBlobStatus(const std::vector<uint64_t>& missing, const std::vector<uint64_t>& have);
        void HandleCachedColumn(const proto::LevelChunkPacket& packet, const ChunkLoadContext& context);
        void HandleCacheMiss(const proto::ClientCacheMissResponsePacket& packet);
        std::vector<uint8_t> JoinBlobs(BlobWait& wait);
        void DecodeSubChunkBodies(const std::vector<SubChunkBody>& bodies);
        void RetryBlobWaits();

    private:
        GameSession& game;
    };
}
