#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace perlin {
    enum class FoliageTintKind { Other, Untinted, Biome, Evergreen, Birch, Dry };
    constexpr std::array<float, 3> TintRgb(uint32_t rgb) {
        return {((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f};
    }
    constexpr uint32_t kJavaEvergreen = 0x619961, kJavaBirch = 0x80a755;
    // Java 26.3 BlockColors.register: the registered block, not texture saturation,
    // determines whether a foliage tint is applied. Leave custom blocks to their own rules.
    constexpr FoliageTintKind JavaFoliageKind(std::string_view name) {
        if (!name.starts_with("minecraft:"))
            return FoliageTintKind::Other;
        name.remove_prefix(10);
        if (name == "spruce_leaves")
            return FoliageTintKind::Evergreen;
        if (name == "birch_leaves")
            return FoliageTintKind::Birch;
        if (name == "leaf_litter")
            return FoliageTintKind::Dry;
        if (name == "oak_leaves" || name == "jungle_leaves" || name == "acacia_leaves" ||
            name == "dark_oak_leaves" || name == "mangrove_leaves" || name == "vine")
            return FoliageTintKind::Biome;
        if (name.ends_with("_leaves") || name == "azalea_leaves_flowered" || name.contains("cave_vines") ||
            name.contains("weeping_vines") || name.contains("twisting_vines"))
            return FoliageTintKind::Untinted;
        return FoliageTintKind::Other;
    }
    struct JavaFoliageEntry {
        std::string_view biome;
        uint32_t foliage, dry;
        float temperature, downfall;
        bool explicitFoliage, explicitDry;
    };
    inline constexpr JavaFoliageEntry kJavaFoliageBiomes[] = {
#include "client/systems/blocks/JavaFoliageTable.inc"
    };
    constexpr const JavaFoliageEntry* JavaFoliageBiome(std::string_view name) {
        if (name.starts_with("minecraft:"))
            name.remove_prefix(10);
        else if (name.contains(':'))
            return nullptr;
        // Bedrock names for otherwise equivalent vanilla biomes.
        if (name == "swampland")
            name = "swamp";
        else if (name == "roofed_forest")
            name = "dark_forest";
        else if (name == "mesa")
            name = "badlands";
        else if (name == "mesa_bryce")
            name = "eroded_badlands";
        else if (name == "mesa_plateau_stone" || name == "mesa_plateau_stone_mutated")
            name = "wooded_badlands";
        else if (name == "mesa_plateau" || name == "mesa_plateau_mutated")
            name = "badlands";
        else if (name == "mega_taiga")
            name = "old_growth_pine_taiga";
        else if (name == "redwood_taiga_mutated")
            name = "old_growth_spruce_taiga";
        else if (name == "birch_forest_mutated")
            name = "old_growth_birch_forest";
        else if (name == "ice_plains")
            name = "snowy_plains";
        else if (name == "ice_plains_spikes")
            name = "ice_spikes";
        else if (name == "cold_taiga")
            name = "snowy_taiga";
        else if (name == "mushroom_island" || name == "mushroom_island_shore")
            name = "mushroom_fields";
        else if (name == "extreme_hills")
            name = "windswept_hills";
        else if (name == "extreme_hills_plus_trees")
            name = "windswept_forest";
        else if (name == "extreme_hills_mutated")
            name = "windswept_gravelly_hills";
        else if (name == "jungle_edge" || name == "jungle_edge_mutated")
            name = "sparse_jungle";
        else if (name == "savanna_mutated" || name == "savanna_plateau_mutated")
            name = "windswept_savanna";
        for (const auto& e : kJavaFoliageBiomes)
            if (e.biome == name)
                return &e;
        return nullptr;
    }
    // Safe when the asynchronously loaded biome registry is not yet ready.
    constexpr std::array<float, 3> JavaFoliageFallback(FoliageTintKind kind, std::string_view biome) {
        if (kind == FoliageTintKind::Evergreen)
            return TintRgb(kJavaEvergreen);
        if (kind == FoliageTintKind::Birch)
            return TintRgb(kJavaBirch);
        if (kind == FoliageTintKind::Biome || kind == FoliageTintKind::Dry) {
            const auto* entry = JavaFoliageBiome(biome);
            if (!entry)
                entry = JavaFoliageBiome("plains");
            return TintRgb(kind == FoliageTintKind::Dry ? entry->dry : entry->foliage);
        }
        return TintRgb(0xffffff);
    }

}
