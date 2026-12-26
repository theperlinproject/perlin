#include "perlite/TerrainPreview.hpp"

#include "world/level/levelgen/bedrock/Biomes.hpp"
#include "world/level/levelgen/bedrock/Terrain.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace perlin::server {
    struct TerrainPreview::Data {
        explicit Data(uint64_t seed)
            : terrain(bedrock::Xoroshiro(static_cast<int64_t>(seed)).ForkPositional()), worldSeed(seed),
              salt(static_cast<uint32_t>(seed ^ (seed >> 32))) {}
        bedrock::BedrockTerrain terrain;
        uint64_t worldSeed;
        uint32_t salt;

        // Two rows cover a complete 32-sample tile plus its east and south
        // neighbors. Each worker reuses the generator's 4x8x4 density grid
        // without allocating blocks, running features or retaining a world.
        int Surface(int x, int z) const {
            struct Grid {
                uint64_t seed = 0;
                int cx = 0, cz = 0;
                std::vector<float> density;
            };
            thread_local std::array<Grid, 32> grids;
            thread_local bedrock::TerrainBuffers buffers;
            const int levels = terrain.NoiseLevels();
            const auto corner = [&](int qx, int qz) {
                const int cx = qx >> 2, cz = qz >> 2;
                auto& grid = grids[(cz & 1) * 16 + (cx & 15)];
                if (grid.density.empty() || grid.seed != worldSeed || grid.cx != cx || grid.cz != cz) {
                    terrain.DensityCorners(cx, cz, buffers, grid.density);
                    grid.seed = worldSeed;
                    grid.cx = cx;
                    grid.cz = cz;
                }
                return grid.density.data() + ((qx & 3) * bedrock::kGridColumns + (qz & 3)) * levels;
            };
            const int qx = x >> 2, qz = z >> 2;
            const auto* a = corner(qx, qz);
            const auto* b = (z & 3) ? corner(qx, qz + 1) : a;
            const auto* c = (x & 3) ? corner(qx + 1, qz) : a;
            const auto* d = (z & 3) && (x & 3) ? corner(qx + 1, qz + 1) : c;
            const float fx = (x & 3) * 0.25f, fz = (z & 3) * 0.25f;
            const auto density = [&](int i) {
                const float left = a[i] + fz * (b[i] - a[i]);
                const float right = c[i] + fz * (d[i] - c[i]);
                return left + fx * (right - left);
            };
            // Only the highest solid block is visible. Interpolate the crossing
            // in the same order as TerrainFill, stopping below the water line.
            float high = density(levels - 1);
            for (int i = levels - 2; i >= 0; --i) {
                const int y = terrain.MinY() + i * bedrock::kCellHeight;
                if (y + bedrock::kCellHeight < bedrock::kSeaLevel)
                    break;
                const float low = density(i);
                if (low > 0) {
                    for (int j = bedrock::kCellHeight - 1; j >= 0; --j)
                        if (low + (j * 0.125f) * (high - low) > 0)
                            return y + j + 1;
                }
                high = low;
            }
            return bedrock::kSeaLevel - 1;
        }
    };

    TerrainPreview::TerrainPreview(uint64_t seed) : data(std::make_shared<Data>(seed)) {}

    int TerrainPreview::BiomeCount() {
        return bedrock::kBiomeTableSize;
    }

    const char* TerrainPreview::BiomeName(int index) {
        return bedrock::kBiomeTable[index].name;
    }

    TerrainPreview::Sample TerrainPreview::At(int x, int z, int stride) const {
        const auto column = data->terrain.Column(x, z);
        const int base =
            stride <= 4 ? data->Surface(x, z)
                        : std::clamp(static_cast<int>(std::round(128.0f * (1.0f + column.offset))), -64, 248);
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
            // Stagger the crown centers inside world-space cells. Sampling
            // just the cell hash made every group of four blocks a flat roof.
            const auto hash = [&](int cx, int cz) {
                uint32_t n = static_cast<uint32_t>(cx) * 0x9e3779b9u ^
                             static_cast<uint32_t>(cz) * 0x85ebca6bu ^ data->salt;
                n ^= n >> 16;
                n *= 0x7feb352du;
                n ^= n >> 15;
                return n;
            };
            int crown = 0;
            const int reach = stride <= 4 ? 1 : 0;
            for (int dz = -reach; dz <= reach; ++dz)
                for (int dx = -reach; dx <= reach; ++dx) {
                    const int cx = (x >> 2) + dx, cz = (z >> 2) + dz;
                    const uint32_t n = hash(cx, cz);
                    if (n % 5 == 0)
                        continue;
                    const int u = x - (cx * 4 + static_cast<int>((n >> 4) & 3));
                    const int v = z - (cz * 4 + static_cast<int>((n >> 6) & 3));
                    const int distance = u * u + v * v;
                    if (distance > (conifers ? 6 : 9) && stride <= 4)
                        continue;
                    const int peak = (conifers ? 8 : 5) + static_cast<int>((n >> 8) % (conifers ? 7 : 4));
                    crown = std::max(crown, peak - std::min(distance, 6) * (conifers ? 2 : 1) / 3);
                }
            if (crown)
                return {base + crown, conifers ? Material::Spruce : Material::Leaves, index};
        }
        if (cold || base > 180)
            return {base, Material::Snow, index};
        return {base, Material::Grass, index};
    }
}
