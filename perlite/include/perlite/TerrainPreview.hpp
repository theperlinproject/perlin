#pragma once

#include <cstdint>
#include <memory>

namespace perlin::server {
    // Stateless view of the overworld climate and terrain splines. No chunk
    // storage, entity simulation or dependency on the lifetime of a server.
    class TerrainPreview {
    public:
        enum class Material { Grass, Sand, Stone, Snow, Water, Leaves, Spruce, Clay, Count };
        struct Sample {
            int height;
            Material material;
            int biome;
        };
        static int BiomeCount();
        static const char* BiomeName(int index);
        explicit TerrainPreview(uint64_t seed);
        Sample At(int x, int z, int stride) const;

    private:
        struct Data;
        std::shared_ptr<const Data> data;
    };
}
