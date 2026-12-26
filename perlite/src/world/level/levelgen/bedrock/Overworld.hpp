#pragma once
#include "world/level/levelgen/ChunkCache.hpp"
#include "world/level/levelgen/Generator.hpp"
#include "world/level/levelgen/bedrock/BiomeVolume.hpp"
#include "world/level/levelgen/bedrock/Biomes.hpp"
#include "world/level/levelgen/bedrock/Carvers.hpp"
#include "world/level/levelgen/bedrock/Fill.hpp"
#include "world/level/levelgen/bedrock/SpawnRules.hpp"
#include "world/level/levelgen/bedrock/Surface.hpp"
#include "world/level/levelgen/feature/OverworldFeatures.hpp"
#include "world/level/structure/Structures.hpp"

#include <array>
#include <memory>

namespace perlin::server::bedrock {
    class OverworldBackend final : public TerrainBackend {
    public:
        explicit OverworldBackend(const ServerConfig& config);

        const char* Name() const override {
            return "bedrock/overworld";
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
        const SpawnRules* BedrockSpawns() const override {
            return &spawnRules;
        }
        bool FindSpawn(int& x, int& y, int& z) override;
        bool LocateBiome(int biome, int fromX, int fromZ, int radius, const std::atomic<bool>& cancel, int& x,
                         int& y, int& z) override;
        bool LocateStructure(const std::string& type, int fromX, int fromZ, int radius, int& x, int& z,
                             bool& available) override;

    private:
        struct Terrain {
            ProtoChunk blocks;
            BiomeVolume biomes;
        };
        // One chunk through biomes, noise, surface and carvers.
        Terrain Build(int chunkX, int chunkZ) const;
        std::shared_ptr<const CornerColumns> Corners(int chunkX, int chunkZ) const;
        BiomeVolume Biomes(int chunkX, int chunkZ) const;
        SurfaceWindow Surfaces(int chunkX, int chunkZ) const;

        // The biome ids of an 8-block column, sampled every 8 blocks upwards.
        using BiomeSamples = std::vector<int>;
        std::shared_ptr<const BiomeSamples> SamplesAt(int x8, int z8) const;
        std::shared_ptr<const SurfaceWindow::Tile> SurfaceTile(int chunkX, int chunkZ) const;
        int BiomeAt(int x, int y, int z) const;
        int GroundAt(int x, int z) const;

        int64_t seed;
        PositionalFactory random;
        BedrockTerrain terrain;
        BufferNoises cornerNoises;
        AquiferNoises aquiferNoises;
        TerrainFill fill;
        SurfacePass surface;
        Carvers carvers;
        OverworldFeatures features;
        SpawnRules spawnRules;
        std::unique_ptr<structure::StructureGenerator> structures;
        mutable ChunkCache<CornerColumns> corners{1024};
        mutable ChunkCache<BiomeSamples> biomeSamples{16384};
        mutable ChunkCache<SurfaceWindow::Tile> surfaceTiles{16384};
    };
}
