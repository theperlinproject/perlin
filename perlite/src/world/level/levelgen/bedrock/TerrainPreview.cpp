#include "perlite/TerrainPreview.hpp"

#include "world/level/levelgen/bedrock/Biomes.hpp"
#include "world/level/levelgen/bedrock/Terrain.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace perlin::server {
    struct TerrainPreview::Data {
        explicit Data(uint64_t seed)
            : terrain(bedrock::Xoroshiro(static_cast<int64_t>(seed)).ForkPositional()),
              salt(static_cast<uint32_t>(seed ^ (seed >> 32))) {}
        bedrock::BedrockTerrain terrain;
        uint32_t salt;
    };

    TerrainPreview::TerrainPreview(uint64_t seed) : data(std::make_shared<Data>(seed)) {}

    int TerrainPreview::BiomeCount() {
        return bedrock::kBiomeTableSize;
    }

    const char* TerrainPreview::BiomeName(int index) {
        return bedrock::kBiomeTable[index].name;
    }

    TerrainPreview::Sample TerrainPreview::At(int x, int z, int stride) const {
        // The zero-depth plane of the overworld spline follows its continents,
        // rivers and mountain ranges without filling underground density cells.
        const auto column = data->terrain.Column(x, z);
        const int base = std::clamp(static_cast<int>(std::round(128.0f * (1.0f + column.offset))), -64, 248);
        const auto& tree = bedrock::BiomeTree::Overworld();
        const auto nearest = tree.Find(column.Point(std::max(base, bedrock::kSeaLevel)), nullptr);
        const int index = tree.EntryOf(nearest).biome;
        if (base < bedrock::kSeaLevel)
            return {bedrock::kSeaLevel, Material::Water, index};
        const std::string_view biome = BiomeName(index);
        if (biome.contains("badlands"))
            return {base, Material::Clay, index};
        if (biome.contains("desert") || biome.contains("beach"))
            return {base, Material::Sand, index};
        if (biome.contains("stony") || biome.contains("windswept_gravelly"))
            return {base, Material::Stone, index};
        const bool cold = biome.contains("snow") || biome.contains("frozen") || biome == "jagged_peaks";
        const bool conifers = biome.contains("taiga") || biome == "grove";
        const bool trees = conifers || biome.contains("forest") || biome.contains("jungle") ||
                           biome.contains("cherry") || biome.contains("swamp");
        if (trees) {
            // Anchor crowns in world space so the same slope survives a change of level.
            uint32_t n = static_cast<uint32_t>(x >> 2) * 0x9e3779b9u ^
                         static_cast<uint32_t>(z >> 2) * 0x85ebca6bu ^ data->salt;
            n ^= n >> 16;
            n *= 0x7feb352du;
            n ^= n >> 15;
            if (stride >= 8 || n % 5 != 0)
                return {base + (conifers ? 8 : 5) + static_cast<int>((n >> 8) % 4),
                        conifers ? Material::Spruce : Material::Leaves, index};
        }
        if (cold || base > 180)
            return {base, Material::Snow, index};
        return {base, Material::Grass, index};
    }
}
