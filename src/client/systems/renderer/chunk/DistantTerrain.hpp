#pragma once

#include "world/level/chunk/ChunkSection.hpp"

#include <array>
#include <bitset>
#include <memory>
#include <cstdint>
#include <list>
#include <unordered_map>
#include <vector>

namespace perlin {
    class Tessellator;

    // Extracted by mesh workers. The atlas index, tint and light come from the same
    // top face, so packs, biome colors and time-of-day lighting still apply.
    struct SurfaceSample {
        float height = 0;
        uint32_t color = 0;
        uint32_t light = 0;
        bool operator==(const SurfaceSample&) const = default;
    };
    struct TerrainShell;
    struct ChunkSurface : std::array<SurfaceSample, 256> {
        std::shared_ptr<const TerrainShell> shell;
    };
    ChunkSurface SampleTerrain(ChunkPos pos, const Tessellator& mesh);

    // One session's explored terrain. Only the render thread mutates the pyramid.
    // 32x32 cells per tile. The first level has one sample per block.
    class DistantTerrain {
    public:
        DistantTerrain() = default;
        DistantTerrain(const DistantTerrain&) = delete;
        DistantTerrain& operator=(const DistantTerrain&) = delete;

        static constexpr int kLevels = 9;
        static constexpr int kTileSide = 32;
        static constexpr int kMaxVisible = 512;
        static constexpr int kMaxCachedPerLevel = 512;
        using Mask = std::bitset<kTileSide * kTileSide>;

        struct Draw {
            ChunkPos origin;
            int level;
            uint64_t revision;
            Mask mask;
            int distanceSquared;
            int WidthChunks() const {
                return 2 << level;
            }
        };

        void Record(ChunkPos pos, const ChunkSurface& surface);
        void Select(ChunkPos camera, int fullRadius, int horizonRadius);
        // Removed before new uploads so parent and child meshes never overlap.
        const std::vector<ChunkPos>& Removed() const {
            return removed;
        }
        bool Next(Draw& draw, Tessellator& mesh);
        const auto& Resident() const {
            return resident;
        }
        size_t CachedTiles() const;

    private:
        struct Tile {
            std::array<SurfaceSample, kTileSide * kTileSide> cells{};
            Mask occupancy;
            uint64_t revision = 0;
            std::list<ChunkPos>::iterator recent;
        };
        struct Layer {
            std::unordered_map<ChunkPos, Tile, ChunkPosHash> tiles;
            std::list<ChunkPos> recent;
            Tile& Touch(ChunkPos origin);
        };
        std::array<Layer, kLevels> layers;
        std::unordered_map<ChunkPos, Draw, ChunkPosHash> resident;
        std::vector<Draw> pending;
        std::vector<ChunkPos> removed;
        ChunkPos camera{};
        int fullRadius = 0, horizonRadius = 0;
        uint64_t revision = 0;
        bool dirty = true;

        struct Detail {
            std::shared_ptr<const TerrainShell> shell;
            std::list<ChunkPos>::iterator recent;
        };
        std::unordered_map<ChunkPos, Detail, ChunkPosHash> details;
        std::list<ChunkPos> recentDetails;
        size_t detailBytes = 0;
        void RecordDetail(ChunkPos pos, const ChunkSurface& surface);
        void Visit(ChunkPos origin, int level);
        void Build(const Draw& draw, const Tile& tile, Tessellator& mesh) const;
    };
}
