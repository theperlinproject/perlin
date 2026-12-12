#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>
#include "world/level/chunk/ChunkBounds.hpp"
#include "world/movement/java/1.20.1/Pistons.hpp"

namespace perlin {
    struct ChunkPos {
        int x, z;
        bool operator==(const ChunkPos& o) const {
            return x == o.x && z == o.z;
        }
    };

    struct ChunkPosHash {
        size_t operator()(const ChunkPos& p) const noexcept {
            // Power-of-two bucket tables must see both coordinates in their low bits.
            // Use unsigned packing (negative X previously shifted a signed value).
            uint64_t v =
                (static_cast<uint64_t>(static_cast<uint32_t>(p.x)) << 32) | static_cast<uint32_t>(p.z);
            v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ull;
            v = (v ^ (v >> 27)) * 0x94d049bb133111ebull;
            return static_cast<size_t>(v ^ (v >> 31));
        }
    };

    class Cells16 {
    public:
        bool Empty() const {
            return !narrow && !wide;
        }
        uint16_t Get(int cell) const {
            return narrow ? palette[narrow[static_cast<size_t>(cell)]] : wide[static_cast<size_t>(cell)];
        }
        void Reset();
        void Fill(uint16_t value);
        void Set(int cell, uint16_t value);
        void Load(const uint16_t* cells);
        void CopyOut(int cell, int n, uint16_t* out) const;
        bool AllZero(int cell, int n) const;
        bool Equals(const Cells16& other) const;
        size_t Bytes() const;
        Cells16 Clone() const;

    private:
        void Widen();
        std::unique_ptr<uint8_t[]> narrow;
        std::unique_ptr<uint16_t[]> wide;
        std::vector<uint16_t> palette;
    };

    struct JavaPiston {
        physics::java1201::MovingBlock block;
        uint16_t finalId;
        uint16_t finalRaw;
    };

    // Java 1.8 supplies authoritative packed block/sky light for each transmitted section.
    struct JavaChunkStates {
        using Section = std::array<uint16_t, 4096>;
        int bottom = 0;
        std::array<std::shared_ptr<const Section>, 24> sections{};
        std::array<std::shared_ptr<const Section>, 24> wireSections{};

        uint16_t Get(int x, int y, int z) const;
        uint16_t WireState(int x, int y, int z) const;

        std::vector<JavaPiston> pistons;
        const JavaPiston* PistonAt(int x, int y, int z) const;
    };

    struct JavaChunkLight {
        bool sky = true;
        int bottom = 0;
        bool authoritative = false;
        std::array<std::shared_ptr<const std::array<uint8_t, 4096>>, 24> sections{};
    };

    class Chunk {
    public:
        static constexpr int SIZE = 16;
        static constexpr int MIN_Y = -64;
        static constexpr int HEIGHT = 384;
        static constexpr int SECTION_COUNT = HEIGHT / 16;
        static constexpr uint8_t DEFAULT_BIOME = 1;

        // Prepared without holding Level::mutex. Biomes belong to the existing
        // section and are deliberately not part of a block-storage replacement.
        struct PreparedSection {
            Cells16 blocks;
            Cells16 liquid;
            uint16_t uniform = 0;
            void SetBlock(int cell, uint16_t id) {
                if (blocks.Empty()) {
                    if (id == uniform)
                        return;
                    blocks.Fill(uniform);
                }
                blocks.Set(cell, id);
            }
            void SetLiquid(int cell, uint16_t id) {
                if (!liquid.Empty() || id != 0)
                    liquid.Set(cell, id);
            }
        };
        static PreparedSection PrepareSection(const uint16_t* cells, const uint16_t* liquidCells = nullptr);

        bool HasSection(int y) const {
            return y >= MIN_Y && y < MIN_Y + HEIGHT && sections[(y - MIN_Y) >> 4] != nullptr;
        }
        uint16_t Get(int x, int y, int z) const;
        // Pure predicate: uniform sections need only one classification.
        int FindBlockBelowPure(int x, int z, int fromY, const std::function<bool(uint16_t)>& accept) const;
        void Set(int x, int y, int z, uint16_t id);
        uint16_t GetLiquid(int x, int y, int z) const;
        void SetLiquid(int x, int y, int z, uint16_t id);
        void ReadLiquid(int x, int z, int yLo, int yHi, uint16_t* out, size_t stride) const;
        uint8_t GetBiome(int x, int y, int z) const;

        bool YRange(int& lo, int& hi) const;
        void ReadColumn(int x, int z, int yLo, int yHi, uint16_t* blocks, uint8_t* biomes,
                        size_t stride) const;

        void ReadBlocks(int x, int z, int yLo, int yHi, uint16_t* blocks, size_t stride) const;
        // True when every block of the section is the same (an absent section is all air); id is that block.
        bool SectionUniform(int section, uint16_t& id) const {
            const auto& s = sections[static_cast<size_t>(section)];
            if (!s) {
                id = 0;
                return true;
            }
            if (s->blocks.Empty()) {
                id = s->uniform;
                return true;
            }
            return false;
        }
        // rows z0..z0+zn-1 of one y layer, n blocks from x0 each, written zStride apart; air where nothing is stored
        void CopyRows(int y, int z0, int zn, int x0, int n, uint16_t* blocks, size_t zStride) const;
        void CopyRun(int y, int z, int x0, int n, uint16_t* blocks, uint8_t* biomes, uint16_t* liquid) const;

        void SetSection(int section, const uint16_t* cells, const uint16_t* liquidCells = nullptr);
        void SetSection(int section, PreparedSection&& prepared);
        void SetBiomeSection(int section, const uint8_t* cells);

        Chunk Clone() const;
        bool SectionEquals(int section, const uint16_t* cells, const uint16_t* liquidCells) const;
        bool SectionEquals(int section, const PreparedSection& prepared) const;
        bool BiomeSectionEquals(int section, const uint8_t* cells) const;
        size_t ApproxBytes() const;

        std::shared_ptr<const JavaChunkLight> javaLight;
        std::shared_ptr<const JavaChunkStates> javaStates;
        uint64_t version = 0;
        uint64_t borderVersion = 0;
        uint64_t incarnation = 0;
        bool streaming = false;
        uint64_t readyAt = 0;
        uint64_t firstSeen = 0;
        bool queued = false;
        bool lodOnly = false;

    private:
        struct Section {
            Cells16 blocks;
            Cells16 liquid;
            std::unique_ptr<std::array<uint8_t, 4096>> biomes;
            uint16_t uniform = 0;
            uint8_t uniformBiome = DEFAULT_BIOME;
            uint16_t Block(int cell) const {
                return blocks.Empty() ? uniform : blocks.Get(cell);
            }
            uint8_t Biome(int cell) const {
                return biomes ? (*biomes)[static_cast<size_t>(cell)] : uniformBiome;
            }
            void SetBlock(int cell, uint16_t id) {
                if (blocks.Empty()) {
                    if (id == uniform)
                        return;
                    blocks.Fill(uniform);
                }
                blocks.Set(cell, id);
            }
        };

        static int Local(int x, int y, int z) {
            return (((y & 15) << 4) + z) * 16 + x;
        }
        static bool InBounds(int x, int y, int z) {
            return x >= 0 && x < SIZE && z >= 0 && z < SIZE && y >= MIN_Y && y < MIN_Y + HEIGHT;
        }
        Section& Ensure(int section);

        std::array<std::unique_ptr<Section>, SECTION_COUNT> sections;
    };

    struct DirtyChunk {
        ChunkPos pos;
        bool exists = false;
        uint64_t version = 0;
        uint64_t borderVersion = 0;
        bool streaming = false;
        uint64_t firstSeen = 0;
        uint64_t readyAt = 0;
        bool lodOnly = false;
    };

    class Level {
    public:
        struct ChunkWriteTarget {
            uint64_t generation = 0;
            uint64_t incarnation = 0;
        };
        void DrainDirty(std::vector<DirtyChunk>& out);
        void MarkAllDirty();
        static uint64_t NowMs();

        struct SnapshotCell {
            uint16_t primary = 0, secondary = 0;
            uint8_t biome = 0;
            bool loaded = false;
        };
        std::vector<SnapshotCell> SnapshotRegion(int x, int y, int z, uint32_t w, uint32_t h,
                                                 uint32_t d) const;
        uint16_t GetBlock(int x, int y, int z) const;
        uint16_t GetBlock(int x, int y, int z, bool& loaded) const;
        uint16_t GetLiquid(int x, int y, int z) const;
        void SetLiquid(int x, int y, int z, uint16_t id);
        uint8_t GetBiome(int x, int y, int z) const;
        void SetBlock(int x, int y, int z, uint16_t id);
        void SetJavaBlock(int x, int y, int z, uint16_t id, uint16_t raw, uint16_t wireState = UINT16_MAX,
                          const JavaPiston* piston = nullptr);
        std::vector<physics::java1201::MovingBlock> AdvanceJavaPistons();
        void SetJavaAppearance(int x, int y, int z, uint16_t id);
        std::shared_ptr<const JavaChunkStates> JavaStatesSnapshot(int cx, int cz) const;
        std::optional<uint16_t> GetJavaBlock(int x, int y, int z) const;
        // Chunk.getLightSubtracted(pos, 0): the larger of the block and sky light.
        std::optional<int> GetJavaLight(int x, int y, int z) const;
        void SetJavaProtocol(uint32_t value) {
            javaProtocol.store(value, std::memory_order_release);
        }
        uint32_t JavaProtocol() const {
            return javaProtocol.load(std::memory_order_acquire);
        }
        bool HasJavaStates() const {
            return javaStateEnabled.load(std::memory_order_acquire);
        }
        void SetJavaStates(int cx, int cz, JavaChunkStates states, uint16_t mask, bool full);
        bool EnsureChunk(int cx, int cz, bool streaming = false, bool lodOnly = false);
        bool PromoteLodOnly(int cx, int cz);
        bool RemoveLodOnly(int cx, int cz);
        void MarkComplete(int cx, int cz);
        bool HasChunk(int cx, int cz) const;
        bool ColumnReady(int cx, int cz) const;
        uint64_t AreaVersion(int cx, int cz) const;
        bool HasSectionAt(int x, int y, int z) const;
        // Appends only loaded columns outside the publisher square.
        void CollectOutsideChunks(int cx, int cz, int radius, std::vector<ChunkPos>& out) const;
        bool RemoveChunk(int cx, int cz);
        bool RemoveChunkIf(int cx, int cz, uint64_t incarnation);
        void SetSubChunk(int cx, int cz, int absSubY, const uint16_t* cells,
                         const uint16_t* liquidCells = nullptr);
        bool SetPreparedSubChunk(int cx, int cz, int absSubY, Chunk::PreparedSection&& prepared,
                                 ChunkWriteTarget target);
        ChunkWriteTarget CaptureChunkWriteTarget(int cx, int cz) const;
        // Unlike the renderer's clearCounter, this also invalidates work that was
        // prepared before a rewind or a world transfer.
        uint64_t IngestGeneration() const {
            return ingestGeneration.load(std::memory_order_acquire);
        }
        JavaChunkLight JavaLightSnapshot(int cx, int cz) const;
        void SetJavaLighting(int cx, int cz, JavaChunkLight light, bool full);
        void SetBiomeSubChunk(int cx, int cz, int absSubY, const uint8_t* cells);
        void Clear();

        void EnableUndo(size_t capBytes);
        void SetEpoch(int64_t epoch) {
            currentEpoch.store(epoch);
        }
        int64_t Epoch() const {
            return currentEpoch.load();
        }
        bool RewindTo(int64_t epoch);
        bool CanRewindTo(int64_t epoch) const;
        void TakeFrom(Level& other);

    private:
        struct UndoEntry {
            int64_t epoch = 0;
            ChunkPos pos{0, 0};
            bool existed = false;
            Chunk data;
            size_t bytes = 0;
        };
        void LogBefore(const ChunkPos& pos);
        std::deque<UndoEntry> undo;
        std::unordered_map<ChunkPos, int64_t, ChunkPosHash> loggedEpoch;
        size_t undoBytes = 0, undoCap = 0;
        bool undoOn = false;
        int64_t undoFloor = 0;
        std::atomic<int64_t> currentEpoch{0};
        std::atomic<uint64_t> ingestGeneration{0};
        // Protected by mutex; only Level mutates chunk membership.
        mutable ChunkBounds loadedBounds;

        void Touch(const ChunkPos& pos, Chunk& chunk) {
            if (!chunk.queued) {
                chunk.queued = true;
                dirty.push_back(pos);
            }
        }
        void TouchNeighbors(int cx, int cz);
        void SetBlockLocked(int x, int y, int z, uint16_t id, std::optional<uint16_t> raw,
                            uint16_t wireState = UINT16_MAX, const JavaPiston* piston = nullptr);

    public:
        int FindBlockBelow(int x, int z, int fromY, const std::function<bool(uint16_t)>& accept) const;
        // Identical search result for deterministic, side-effect-free predicates.
        int FindBlockBelowPure(int x, int z, int fromY, const std::function<bool(uint16_t)>& accept) const;

        std::unordered_map<ChunkPos, Chunk, ChunkPosHash> chunks;
        std::vector<ChunkPos> dirty;
        mutable std::mutex mutex;
        std::atomic<int> lodOnlyCount{0};
        std::vector<physics::java1201::PistonCell> activePistons;
        std::atomic<bool> javaStateEnabled{false};
        std::atomic<uint32_t> javaProtocol{0};
        std::atomic<uint64_t> changeCounter{0};
        // Starts at a value no other level has used, so a renderer that remembers (level, counter)
        // sees a new level even when it is allocated at the address of the one before it (leaving one
        // singleplayer world and opening another).
        std::atomic<uint64_t> clearCounter{NextClearBase()};
        static uint64_t NextClearBase() {
            static std::atomic<uint64_t> next{0};
            return next.fetch_add(1, std::memory_order_relaxed) << 32;
        }
        // The chunk light kept between meshes (LightStore); only touched with mutex held.
        std::shared_ptr<void> lightCache;
    };
    // Scoped reader for a raw Java block update / column appearance pass.
    // Raw states are immutable COW snapshots; discard the reader before the
    // next raw-state mutation. Appearance-only writes do not invalidate it.
    class JavaBlockSnapshotReader {
    public:
        explicit JavaBlockSnapshotReader(const Level& level) : level(level) {}
        std::optional<uint16_t> Get(int x, int y, int z) {
            const int cx = x >> 4, cz = z >> 4;
            // A 3x3 neighborhood fits without aliasing in a 4x4 tile.
            auto& e = columns[(static_cast<unsigned>(cz) & 3u) * 4 + (static_cast<unsigned>(cx) & 3u)];
            if (!e.valid || e.x != cx || e.z != cz) {
                e.states = level.JavaStatesSnapshot(cx, cz);
                e.x = cx;
                e.z = cz;
                e.valid = true;
            }
            if (!e.states)
                return std::nullopt;
            return e.states->Get(x, y, z);
        }

    private:
        struct Entry {
            int x = 0, z = 0;
            bool valid = false;
            std::shared_ptr<const JavaChunkStates> states;
        };
        const Level& level;
        std::array<Entry, 16> columns{};
    };

}
