#pragma once
#include <cstdint>
#include <algorithm>

namespace perlin::server::weather {
    struct Climate {
        uint8_t id;
        float temperature, downfall;
    };
    // Base temperature and downfall from BDS 1.26.66.1 biome documents, keyed by
    // the network biome IDs used by the current terrain generator.
    inline constexpr Climate kClimates[] = {
        {0, 0.500000f, 0.500000f},    // ocean
        {1, 0.800000f, 0.400000f},    // plains
        {2, 2.000000f, 0.000000f},    // desert
        {3, 0.200000f, 0.300000f},    // extreme_hills
        {4, 0.700000f, 0.800000f},    // forest
        {5, 0.250000f, 0.800000f},    // taiga
        {6, 0.800000f, 0.900000f},    // swampland
        {7, 0.500000f, 0.500000f},    // river
        {8, 2.000000f, 0.000000f},    // hell
        {9, 0.500000f, 0.500000f},    // the_end
        {11, 0.000000f, 0.500000f},   // frozen_river
        {12, 0.000000f, 0.500000f},   // ice_plains
        {14, 0.900000f, 1.000000f},   // mushroom_island
        {16, 0.800000f, 0.400000f},   // beach
        {21, 0.950000f, 0.900000f},   // jungle
        {23, 0.950000f, 0.800000f},   // jungle_edge
        {24, 0.500000f, 0.500000f},   // deep_ocean
        {25, 0.200000f, 0.300000f},   // stone_beach
        {26, 0.050000f, 0.300000f},   // cold_beach
        {27, 0.600000f, 0.600000f},   // birch_forest
        {29, 0.700000f, 0.800000f},   // roofed_forest
        {30, -0.500000f, 0.400000f},  // cold_taiga
        {32, 0.300000f, 0.800000f},   // mega_taiga
        {34, 0.200000f, 0.300000f},   // extreme_hills_plus_trees
        {35, 1.200000f, 0.000000f},   // savanna
        {36, 1.000000f, 0.000000f},   // savanna_plateau
        {37, 2.000000f, 0.000000f},   // mesa
        {38, 2.000000f, 0.000000f},   // mesa_plateau_stone
        {40, 0.500000f, 0.500000f},   // warm_ocean
        {42, 0.500000f, 0.500000f},   // lukewarm_ocean
        {43, 0.500000f, 0.500000f},   // deep_lukewarm_ocean
        {44, 0.500000f, 0.500000f},   // cold_ocean
        {45, 0.500000f, 0.500000f},   // deep_cold_ocean
        {46, 0.000000f, 0.500000f},   // frozen_ocean
        {47, 0.500000f, 0.500000f},   // deep_frozen_ocean
        {48, 0.950000f, 0.900000f},   // bamboo_jungle
        {129, 0.800000f, 0.400000f},  // sunflower_plains
        {131, 0.200000f, 0.300000f},  // extreme_hills_mutated
        {132, 0.700000f, 0.800000f},  // flower_forest
        {140, 0.000000f, 1.000000f},  // ice_plains_spikes
        {155, 0.600000f, 0.600000f},  // birch_forest_mutated
        {160, 0.250000f, 0.800000f},  // redwood_taiga_mutated
        {163, 2.000000f, 0.000000f},  // savanna_mutated
        {165, 2.000000f, 0.000000f},  // mesa_bryce
        {178, 2.000000f, 0.000000f},  // soulsand_valley
        {179, 2.000000f, 0.000000f},  // crimson_forest
        {180, 2.000000f, 0.000000f},  // warped_forest
        {181, 2.000000f, 0.000000f},  // basalt_deltas
        {182, -0.700000f, 0.900000f}, // jagged_peaks
        {183, -0.700000f, 0.900000f}, // frozen_peaks
        {184, -0.300000f, 0.900000f}, // snowy_slopes
        {185, -0.200000f, 0.800000f}, // grove
        {186, 0.300000f, 0.800000f},  // meadow
        {187, 0.900000f, 0.000000f},  // lush_caves
        {188, 0.200000f, 0.000000f},  // dripstone_caves
        {189, 1.000000f, 0.300000f},  // stony_peaks
        {190, 0.800000f, 0.400000f},  // deep_dark
        {191, 0.800000f, 0.900000f},  // mangrove_swamp
        {192, 0.300000f, 0.800000f},  // cherry_grove
        {193, 0.700000f, 0.800000f},  // pale_garden
        {194, 0.800000f, 0.400000f},  // sulfur_caves
        {195, 0.600000f, 0.600000f},  // dappled_forest
    };
    inline bool RainBiome(uint8_t id, int y) {
        for (const auto& c : kClimates)
            if (c.id == id) {
                // Approximate altitude cooling; exact position-dependent native temperature noise is outstanding.
                return c.downfall > 0 && c.temperature - std::max(0, y - 80) * (0.05f / 40) >= 0.15f;
            }
        return false;
    }
    // Deserts, savannas and badlands, where it never rains.
    inline bool DryBiome(uint8_t id) {
        for (const auto& c : kClimates)
            if (c.id == id)
                return c.downfall == 0 && c.temperature >= 1;
        return false;
    }
    template <class Covered> bool OpenSky(int y, int top, Covered covered) {
        for (int at = y + 1; at <= top; ++at)
            if (covered(at))
                return false;
        return true;
    }
}
