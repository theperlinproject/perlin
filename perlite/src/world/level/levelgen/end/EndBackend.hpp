#pragma once
#include "world/level/levelgen/Generator.hpp"
#include "world/level/levelgen/end/EndDensity.hpp"

namespace perlin::server::theend {
    class EndBackend final : public TerrainBackend {
    public:
        explicit EndBackend(const ServerConfig& config);
        const char* Name() const override {
            return "bedrock/end";
        }
        void Generate(std::span<const ChunkPos> positions, std::span<ChunkColumn> out) override;
        bool ThreadSafe() const override {
            return true;
        }
        bool Decorates() const override {
            return true;
        }
        void Decorate(ChunkPos pos, const ChunkColumn* const region[], ChunkColumn& out) const override;
        bool HasBiomes() const override {
            return true;
        }
        bool LocateBiome(int biome, int fromX, int fromZ, int radius, const std::atomic<bool>& cancel, int& x,
                         int& y, int& z) override;

    private:
        // The generator's biome index of a chunk; every one is the same biome to the client.
        int BiomeOf(int chunkX, int chunkZ, const IslandField& field) const;
        int64_t seed;
        Density density;
        uint16_t endStone;
        int center, highlands, midlands, islands, barrens;
    };
}
