#pragma once
#include "util/Nbt.hpp"
#include "world/level/chunk/Chunk.hpp"
#include "world/level/storage/LevelDb.hpp"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <string>
#include <vector>

namespace perlin::server {

    class ChunkStore {
    public:
        virtual ~ChunkStore() = default;
        virtual bool LoadChunk(int dimension, ChunkPos pos, ChunkColumn& out) = 0;
        virtual void SaveChunk(int dimension, ChunkPos pos, const ChunkColumn& column) = 0;
        // Saves a snapshot of the column without blocking the caller; by default it saves in place.
        virtual void QueueChunk(int dimension, ChunkPos pos, std::shared_ptr<const ChunkColumn> column) {
            SaveChunk(dimension, pos, *column);
        }
    };

    struct LevelInfo {
        std::string name;
        uint64_t seed = 0;
        int spawnX = 0, spawnY = 64, spawnZ = 0;
        int64_t time = 0;
        int64_t currentTick = 0;
        int gameType = 0;
        int difficulty = 1;
        int generator = 1;
        std::string perliteGenerator; // explicit backend, not the Bedrock Generator enum
        bool commandsEnabled = true;
        bool hardcore = false;
        std::string flatLayers; // "minecraft:bedrock*1,minecraft:dirt*2,..." bottom up; empty when not flat
        bool generateStructures = true;
        bool raining = false;
        bool thundering = false;
        std::vector<std::pair<std::string, int>> intRules;
        std::vector<std::pair<std::string, bool>> boolRules;
    };

    class WorldStorage final : public ChunkStore {
    public:
        static constexpr int kChunkVersion = 40;
        static constexpr int32_t kBlockStateVersion = (1 << 24) | (21 << 16) | (60 << 8) | 33;

        bool Open(const std::string& worldDir, std::string& error);
        void Close();
        bool IsOpen() const {
            return db.IsOpen();
        }
        const std::string& Directory() const {
            return dir;
        }

        ~WorldStorage() override;
        bool LoadChunk(int dimension, ChunkPos pos, ChunkColumn& out) override;
        void SaveChunk(int dimension, ChunkPos pos, const ChunkColumn& column) override;
        // Encoded and written by a background thread, only the newest version of a chunk that is queued
        // again. Loads see queued saves before they reach the disk.
        void QueueChunk(int dimension, ChunkPos pos, std::shared_ptr<const ChunkColumn> column) override;
        // The background thread writes everything saved so far.
        void FlushSoon();
        // Everything saved so far is on the disk when this returns true.
        bool Flush(std::string* error = nullptr);

        bool LoadLevel(LevelInfo& info) const;
        bool SaveLevel(const LevelInfo& info) const;

        bool LoadPlayer(const std::string& id, nbt::Value& data) const;
        // The player of a world that was made in the game itself, in the form of SavePlayer.
        bool LoadGameOwner(nbt::Value& data) const;
        void SavePlayer(const std::string& id, const nbt::Value& data);
        std::vector<std::string> PlayerIds() const;

        // Perlite's versioned entity snapshot. It deliberately does not claim BDS actorprefix/digp interoperability.
        bool BindCustomDimension(const std::string& id) {
            const std::string key = "perlite:dimension:v1:3";
            std::string value;
            bool missing = false;
            if (db.Get(key, value, missing))
                return value == id;
            if (!missing)
                return false;
            db.Put(key, id);
            return db.Commit() && db.Get(key, value) && value == id;
        }
        bool LoadActors(int dimension, nbt::Value& data) const;
        void SaveActors(int dimension, const nbt::Value& data);

        std::vector<nbt::Value> LoadBlockEntities(int dimension, ChunkPos pos) const;
        void SaveBlockEntities(int dimension, ChunkPos pos, const std::vector<nbt::Value>& entities);

        static std::string ChunkKey(int dimension, ChunkPos pos, uint8_t tag);
        static void EncodeSubChunk(const ChunkColumn& column, int section, int yIndex, std::string& out);
        static bool DecodeSubChunk(std::string_view data, SectionBlocks& out);
        static bool DecodeBiomeData(std::string_view data, int dimension, ChunkColumn& out);
        static std::string EncodeBiomeData(int dimension, const ChunkColumn& column);
        static nbt::Value LevelTags(const LevelInfo& info);
        static void ReadLevelTags(const nbt::Value& root, LevelInfo& info);
        static void ConvertGameOwner(nbt::Value& data);

    private:
        using Chunks = std::map<std::tuple<int, int32_t, int32_t>, std::shared_ptr<const ChunkColumn>>;
        void WakeSaver();
        void SaverLoop();

        std::string dir;
        LevelDb db;
        // Between the threads that load and save chunks and the saver.
        std::mutex saveMutex;
        std::condition_variable saveWake, saveIdle;
        Chunks queued, writing;
        // Only the saver uses them.
        std::array<std::unordered_set<ChunkPos, ChunkPosHash>, kDimensionCount> written;
        bool firstSession = false;
        bool flushWanted = false;
        bool saverStopping = false;
        std::thread saver;
    };
}
