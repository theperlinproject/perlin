#pragma once
#include "client/systems/multiplayer/bedrock/SubChunkQueue.hpp"

#include <condition_variable>
#include <thread>
#include <tuple>
#include <unordered_map>
#include "world/level/Level.hpp"
#include "world/level/chunk/ChunkBounds.hpp"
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
    struct SubChunkData;
    struct DimensionRange;
    struct MovementProtocolTestAccess;
    struct ChunkPipelineTestAccess;
}

namespace perlin::bedrock {
    class GameSession;

    struct ChunkPipeline {
        explicit ChunkPipeline(GameSession& game);
        void Reload();
        void PumpRequests(int budget);
        int PendingSubChunkRequests() const;

    private:
        friend class GameSession;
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
            SectionBlocks storage;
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
        void Enqueue(const Level& level, uint32_t id, std::vector<uint8_t> body,
                     const net::context::Settings& codec, bool besidePlayer = false);
        bool TakeBatch(std::deque<ChunkPacket>& batch);
        bool IsCurrent(const ChunkPacket& packet);
        void Finish(ChunkPacket& packet);
        bool Backpressured();
        BarrierResult WaitForEarlierWork(const Level& level, uint64_t generation);
        // The next movement tick must see every block change beside the player that was received. Terrain
        // ahead in the queue does not hold the frame up for longer than this. Return the remaining backlog.
        size_t SettleBlocksBesidePlayer(std::chrono::milliseconds longest = std::chrono::milliseconds(4));
        // False when the work was cancelled.
        bool WaitFor(std::unique_lock<std::mutex>& lock, uint64_t sequence,
                     std::optional<std::chrono::milliseconds> longest = {});
        void WaitUntilIdle();
        bool Idle();
        void CancelQueuedWorkLocked();
        void CancelQueuedWork();
        bool Rewind(Level& level, int64_t epoch);
        void ClearBlobWaits();
        // Both need requestMutex. A reload retains the known columns.
        void ClearRequests();
        void ClearColumns();

        std::deque<ChunkPacket> in;
        size_t queuedBytes = 0, activeBytes = 0, activeCount = 0;
        bool stop = false;
        bool busy = false;
        uint64_t submitted = 0, completed = 0, cancellation = 0;
        uint64_t lastBesidePlayer = 0;
        uint32_t barrierWaiters = 0;
        std::thread::id workerId;

        // Requests, asked by the session's owner and answered on the chunk worker. Taken after commitMutex.
        mutable std::mutex requestMutex;
        std::set<bedrock::SubChunkQueue::Key> requestedSlots;
        using NearestQueue = SubChunkQueue;
        NearestQueue reqQueue;
        NearestQueue reqQueueFar;
        struct ColumnInfo {
            int dim = 0, firstSubY = 0, slots = 0;
            std::vector<uint8_t> biomes;
            uint64_t installed = 0;
            uint64_t incarnation = 0;
            uint64_t Bit(int y) const {
                const auto offset = int64_t(y) - firstSubY;
                return offset >= 0 && offset < 64 ? uint64_t{1} << offset : 0;
            }
        };
        std::unordered_map<ChunkPos, ColumnInfo, ChunkPosHash> columns;
        ChunkBounds columnBounds;
        ColumnInfo& AddColumn(ChunkPos position);
        std::map<bedrock::SubChunkQueue::Key, std::chrono::steady_clock::time_point> inflight;
        std::map<bedrock::SubChunkQueue::Key, int> retries;
        static constexpr int kMaxSubChunkRetries = 3;
        std::map<std::pair<int, int>, int> colPending;
        SeenChunkColumns seenColumns;

        std::atomic<int> nearRadius{1 << 20};
        std::atomic<int64_t> lastColumnMs{0};
        std::atomic<uint64_t> subChunksApplied{0};
        // Guarded by commitMutex.
        struct Counters {
            uint64_t levelChunks = 0, subChunkReplies = 0;
            std::array<uint64_t, 8> results{};
        };
        Counters counters;

        // Only the session's owner uses these.
        int lodScanCentre[2] = {INT32_MIN, INT32_MIN};
        int lodScanRadius = -1;
        uint64_t filledColumns = 0, requestsSent = 0;
        std::chrono::steady_clock::time_point nextBlobSweep{}, nextRequestSweep{}, lastFill{}, lastStatLog{};

        struct BlobWait {
            std::vector<uint64_t> hashes;
            std::vector<std::vector<uint8_t>> parts;
            std::vector<bool> filled;
            size_t missing = 0;
            std::optional<proto::LevelChunkPacket> column;
            bedrock::SubChunkQueue::Key slot{};
            ChunkLoadContext context;
            std::vector<uint8_t> tail;
            std::chrono::steady_clock::time_point askedAt;
        };
        std::mutex blobMutex;
        uint64_t nextBlobWait = 0;
        std::atomic<bool> cacheStalled{false};
        std::unordered_map<uint64_t, BlobWait> blobWaits;
        std::unordered_map<uint64_t, std::vector<uint64_t>> blobWaiters;
        std::atomic<uint64_t> statBlobHit{0}, statBlobMiss{0};
        struct SubChunkBody {
            bedrock::SubChunkQueue::Key key{};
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
        size_t ApplyBiomeColumn(int cx, int cz, const uint8_t* data, size_t size, const DimensionRange& dim);
        void Run();
        void Start();
        void Stop();
        void ResetTracking();
        void ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                    bool forgetLoadOrder = true);
        void CompleteRequest(const bedrock::SubChunkQueue::Key& key, bool retry,
                             uint64_t installedIn = 0, int section = 0);
        void DropSlot(const bedrock::SubChunkQueue::Key& key, std::vector<std::pair<int, int>>& completed);
        void FinishColumns(const std::vector<std::pair<int, int>>& columns);
        void LogChunkStats();
        bool FindBlob(uint64_t hash, std::vector<uint8_t>& out);
        void KeepBlob(uint64_t hash, const std::vector<uint8_t>& blob);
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
