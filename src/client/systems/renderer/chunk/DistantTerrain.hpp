#pragma once

#include "world/level/chunk/ChunkSection.hpp"

#include <array>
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
    using ChunkSurface = std::array<SurfaceSample, 16>;
    ChunkSurface SampleTerrain(ChunkPos pos, const Tessellator& mesh);

    // One session's explored terrain. Only the render thread mutates the pyramid.
    // 8x8 cells per tile, from four blocks per cell up to 64 chunks per cell.
    class DistantTerrain {
    public:
        DistantTerrain() = default;
        DistantTerrain(const DistantTerrain&) = delete;
        DistantTerrain& operator=(const DistantTerrain&) = delete;

        static constexpr int kLevels = 9;
        static constexpr int kTileSide = 8;
        static constexpr int kMaxVisible = 512;
        static constexpr int kMaxCachedPerLevel = 1536;

        struct Draw {
            ChunkPos origin;
            int level;
            uint64_t revision;
            uint64_t mask;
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
            uint64_t occupancy = 0;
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

        void Visit(ChunkPos origin, int level);
        static void Build(const Draw& draw, const Tile& tile, Tessellator& mesh);
    };
}
