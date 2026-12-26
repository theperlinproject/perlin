#pragma once
#include "world/level/levelgen/Generator.hpp"
#include "world/level/levelgen/nether/NetherNoise.hpp"
#include "world/level/levelgen/nether/NetherSurface.hpp"
#include "world/level/levelgen/nether/NetherView.hpp"
#include "world/level/structure/Structures.hpp"

#include <memory>

namespace perlin::server::nether {
    class NetherBackend final : public TerrainBackend {
    public:
        explicit NetherBackend(const ServerConfig& config);
        const char* Name() const override {
            return "bedrock/nether";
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
        bool LocateStructure(const std::string& type, int fromX, int fromZ, int radius, int& x, int& z,
                             bool& available) override;

    private:
        int BiomeAt(int x, int z) const {
            return TableIndex(climate.Biomes(x >> 4, z >> 4).At(x, z));
        }
        int64_t seed;
        Density density;
        Climate climate;
        Surface surface;
        uint16_t netherrack, lava;
        std::unique_ptr<structure::StructureGenerator> structures;
        mutable ChunkCache<SourceBlocks> scattered{256};
    };
}
