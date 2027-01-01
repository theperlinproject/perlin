#pragma once
#include "world/level/BlockPos.hpp"
#include "world/level/chunk/ChunkManager.hpp"

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace perlin {
    class ThreadPool;
}

namespace perlin::server {
    class ChunkStore;
    class EventQueue;
    class PlayerList;
    struct ServerConfig;

    // The chunks of every dimension. The nether and the end start when they are first needed.
    class Dimensions {
    public:
        // The workers generate the chunks and wake `finished`.
        Dimensions(const ServerConfig& config, ThreadPool& workers, EventQueue& finished);
        ~Dimensions();

        void Open(int dimension, std::unique_ptr<TerrainBackend> terrain);
        void SetStore(ChunkStore* store);
        // Forgets the chunks that nobody will see any more and waits for the ones in work, which still
        // read the saved world. The chunks that are there stay for the last save.
        void StopWork();
        void Close();

        // Starts the nether or the end when it does not run yet. The overworld for any other that does not.
        ChunkManager& World(int dimension);
        // The dimension's chunks when it runs, else null.
        ChunkManager* Loaded(int dimension) const;
        bool Valid(int dimension) const;
        bool Beta() const;
        // Air where nothing is loaded.
        uint16_t BlockAt(const BlockPos& at);

        void Pump();
        void SetViewers(const PlayerList& players);
        // `endAnchors` are chunks of the end to keep: x, z and radius.
        void UnloadFar(const PlayerList& players, std::span<const std::array<int, 3>> endAnchors);
        size_t SaveDirty();
        size_t LoadedChunks() const;

    private:
        const ServerConfig& config;
        ThreadPool& workers;
        EventQueue& finished;
        ChunkStore* store = nullptr;
        std::array<std::unique_ptr<ChunkManager>, kDimensionCount> worlds;
    };
}
