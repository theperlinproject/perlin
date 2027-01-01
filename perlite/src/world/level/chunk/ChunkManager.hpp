#pragma once
#include "world/level/chunk/Chunk.hpp"
#include "world/level/chunk/GenerationQueue.hpp"
#include "world/level/levelgen/Generator.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace perlin {
    class ThreadPool;
}

namespace perlin::server {

    class ChunkStore;

    struct ChunkEntry {
        ChunkColumn column;
        bool fresh = false;

        std::vector<uint8_t> payload;
        uint64_t payloadVersion = ~0ull;

        // The chunk's packet, sealed (compressed) once and sent as is to every player who needs it.
        std::vector<uint8_t> sealed;
        uint64_t sealedVersion = ~0ull;
        uint32_t sealedSettings = ~0u;
    };

    class ChunkManager {
    public:
        // Generates on `workers`, on at most `maxThreads` of them at a time; 0 for all.
        ChunkManager(std::unique_ptr<TerrainBackend> backend, ThreadPool& workers, size_t maxThreads = 0,
                     int dimension = kOverworld);
        int DimensionId() const {
            return dimension;
        }
        ~ChunkManager();

        const char* BackendName() const {
            return backend->Name();
        }

        TerrainBackend& Backend() {
            return *backend;
        }

        std::shared_ptr<ChunkEntry> Get(ChunkPos pos);
        // Like Get, but the request is kept even when no player is near the chunk (portal trips).
        std::shared_ptr<ChunkEntry> Request(ChunkPos pos, bool urgent = false);
        std::shared_ptr<ChunkEntry> Peek(ChunkPos pos) const;
        std::shared_ptr<ChunkEntry> Load(ChunkPos pos);

        void Pump();
        std::vector<ChunkPos> TakeReady() {
            return std::exchange(ready, {});
        }

        const std::vector<uint8_t>& Payload(ChunkEntry& entry, ChunkPos pos) const;

        uint16_t GetBlock(int x, int y, int z) const;
        // The loaded column of a chunk, or null.
        const ChunkColumn* Column(int chunkX, int chunkZ) const {
            return FindColumn(chunkX, chunkZ);
        }

        bool SetBlock(int x, int y, int z, uint16_t block);
        // The second (liquid) layer: the water around a waterlogged block.
        uint16_t GetLiquid(int x, int y, int z) const;
        bool SetLiquid(int x, int y, int z, uint16_t block);

        size_t Loaded() const {
            return chunks.size();
        }

        struct Viewer {
            ChunkPos center;
            int radius = 0;
            std::optional<ChunkPos> flightLead;
            bool operator==(const Viewer&) const = default;
        };
        size_t UnloadFar(const std::vector<Viewer>& viewers, int margin);
        // The players' positions and view radii. Workers then generate the queued chunk nearest a
        // player first, and drop queued chunks no player is within reach of any more (they are
        // requested again if a player comes back). Without viewers the queue is first in, first out.
        void SetViewers(std::vector<Viewer> viewers);

        // Called by the workers after each finished batch. Set before the first request.
        void OnFinished(std::function<void()> call) {
            finished = std::move(call);
        }
        // Forgets the chunks that nobody will see any more, before the last save.
        void StopWork();
        void SetStore(ChunkStore* s) {
            store = s;
        }
        ChunkStore* Store() const {
            return store;
        }
        size_t SaveDirty();
        size_t DirtyCount() const {
            return dirty.size();
        }
        size_t Pending() const;

    private:
        void StartWork();
        void Work();
        bool TakeBatch(std::vector<ChunkPos>& batch);
        void Generate(std::vector<ChunkPos> batch);
        std::vector<std::shared_ptr<const ChunkColumn>> Raws(const std::vector<ChunkPos>& wanted);
        void Finish(const std::vector<ChunkPos>& batch, std::vector<ChunkColumn>& columns);

        bool FromStore(ChunkPos pos, ChunkColumn& out);

        std::unique_ptr<TerrainBackend> backend;
        int dimension = kOverworld;
        ChunkStore* store = nullptr;
        std::function<void()> finished;
        std::unordered_set<ChunkPos, ChunkPosHash> dirty;
        std::unordered_map<ChunkPos, std::shared_ptr<ChunkEntry>, ChunkPosHash> chunks;
        // Bumped whenever a chunk leaves `chunks`, so cached pointers to columns can be trusted.
        std::atomic<uint64_t> eraseEpoch{0};
        const uint64_t instanceId = NextInstanceId();
        static uint64_t NextInstanceId() {
            static std::atomic<uint64_t> next{1};
            return next.fetch_add(1);
        }
        const ChunkColumn* FindColumn(int chunkX, int chunkZ) const;
        std::unordered_set<ChunkPos, ChunkPosHash> edited;
        std::unordered_set<ChunkPos, ChunkPosHash> everReady;
        std::unordered_set<ChunkPos, ChunkPosHash> requested;
        std::vector<ChunkPos> ready;

        mutable std::mutex mutex;
        std::condition_variable idle;
        size_t working = 0;
        GenerationQueue queue;
        std::vector<Viewer> viewers;
        std::vector<ChunkPos> dropped;
        std::unordered_set<ChunkPos, ChunkPosHash> pinned; // asked for by Load: never dropped
        std::unordered_set<ChunkPos, ChunkPosHash> urgent; // destination chunks for portal trips
        bool TakeNearest(std::vector<ChunkPos>& batch, size_t take);
        std::vector<std::pair<ChunkPos, std::shared_ptr<ChunkEntry>>> done;
        bool stopping = false;
        struct PendingColumn {
            std::shared_ptr<const ChunkColumn> result;
        };
        std::unordered_map<ChunkPos, std::shared_ptr<PendingColumn>, ChunkPosHash> rawPending;
        std::condition_variable rawReady;
        // Undecorated columns, packed. Rings of chunks around the players need them again.
        std::unordered_map<ChunkPos, std::shared_ptr<const ChunkColumn>, ChunkPosHash> terrain;
        std::deque<ChunkPos> terrainOrder;
        size_t terrainLimit = kLeastTerrain, terrainBytes = 0;
        static constexpr size_t kLeastTerrain = 224;
        void TrimTerrain();

        ThreadPool& workers;
        const size_t maxWorking;
    };
}
