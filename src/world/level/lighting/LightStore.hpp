#pragma once
#include <mutex>
#include "world/level/Level.hpp"
#include "world/level/lighting/ChunkLighting.hpp"
#include "world/level/lighting/LightRegistry.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace perlin {
    // Sky and block light kept per chunk and changed only where the world changed.
    //
    // ChunkLighting::Compute lights a 48x48 window (the chunk and its eight neighbours) for every mesh, so each
    // chunk's light is worked out nine times over and again whenever a neighbour arrives. Here each chunk is lit
    // once when it arrives or changes: its own sources are flooded, the light already in its neighbours flows in,
    // light that leaves it flows out (at most 15 blocks, so into the eight neighbours only), and when it changes or
    // goes away the light that came from it is taken back out first. The values are the same fixed point the
    // window gives (tests/light_store_selftest.cpp checks them against it), so meshes do not change.
    //
    // Every call needs level.mutex held by the caller (shared is enough: the store serialises itself). The store lives in Level::lightCache, which Clear and
    // TakeFrom drop.
    class LightStore {
    public:
        // The store of this level, made on first use; registry gives every block's light properties.
        static LightStore& For(Level& level, const LightRegistry& registry);

        // Brings the chunks around pos up to date, then copies out the 18x18 padded light of rows yLo..yHi in
        // the layout of ChunkLighting::Result.
        void Extract(const Level& level, const ChunkPos& pos, int yLo, int yHi, ChunkLighting::Result& out);
        // Extract without relighting columns that are lit but out of date (their chunk changed since):
        // the old light is used for them, and only columns never lit are lit now. For callers that can
        // show light a moment late while the chunk mesher relights those columns off the render thread.
        // Returns false when a stale column was used as it was.
        bool ExtractLitOnly(const Level& level, const ChunkPos& pos, int yLo, int yHi, ChunkLighting::Result& out);
        // The same two calls for a caller that already holds storeMutex. The render thread and the mod host take
        // it with try_lock so they never wait behind a mesh worker that is relighting columns, and the chunk
        // mesher takes it before the level lock so a worker queued for the store does not hold the level lock.
        void ExtractHeld(const Level& level, const ChunkPos& pos, int yLo, int yHi, ChunkLighting::Result& out);
        bool ExtractLitOnlyHeld(const Level& level, const ChunkPos& pos, int yLo, int yHi,
                                ChunkLighting::Result& out);
        // Every chunk of the level up to date (tests).
        void SyncAll(const Level& level);

        struct Stats {
            uint64_t relit = 0, removed = 0, extracts = 0;
            uint64_t increaseSteps = 0, decreaseSteps = 0;
        };
        const Stats& Counters() const {
            return stats;
        }
        size_t Bytes() const;
        size_t Chunks() const {
            return columns.size();
        }

        explicit LightStore(const LightRegistry& registry);
        // Callers may hold the level's lock shared (several mesh workers at once), so the store's own
        // state (columns, scratch) is guarded here.
        std::mutex storeMutex;
        ~LightStore();

    private:
        static constexpr int kSections = Chunk::SECTION_COUNT;

        struct Column {
            uint64_t version = 0;
            uint32_t dirtySections = 0;
            static_assert(kSections <= 32);
            std::array<std::unique_ptr<uint8_t[]>, kSections> cells;
            std::array<uint8_t, kSections> uniform{};
            uint8_t Get(int section, int cell) const {
                return cells[static_cast<size_t>(section)]
                           ? cells[static_cast<size_t>(section)][static_cast<size_t>(cell)]
                           : uniform[static_cast<size_t>(section)];
            }
            void Set(int section, int cell, uint8_t value);
            void Compact();
        };

        struct Work;
        void CheckGeneration();
        void Sync(const Level& level, const ChunkPos& pos);
        void ExtractRows(const ChunkPos& pos, int yLo, int yHi, ChunkLighting::Result& out) const;
        // Lights the chunk at pos afresh from `now`, or takes it away when now is null.
        void Update(const Level& level, const ChunkPos& pos, const Chunk* now);
        void Prepare(const Level& level, const ChunkPos& pos, bool selfPresent, const Chunk* self);

        std::unordered_map<ChunkPos, Column, ChunkPosHash> columns;
        std::vector<uint16_t> props;
        std::vector<uint16_t> seenIds;
        const LightRegistry& registry;
        uint64_t registryGeneration = 0;
        std::unique_ptr<Work> work;
        Stats stats;
    };
}
