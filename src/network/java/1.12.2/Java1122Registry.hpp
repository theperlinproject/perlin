#pragma once

#include "network/java/JavaSlot.hpp"

namespace perlin::java::v1122 {
    inline constexpr std::array<std::string_view, 16> Colors{
        "white",      "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
        "light_gray", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};
    inline std::string BlockName(uint16_t state) {
        const unsigned id = state >> 4, meta = state & 15;
        if (id == 243)
            return "minecraft:silver_glazed_terracotta";
        if (id <= 197)
            return LegacyBlock(state);
        constexpr std::array<std::string_view, 21> blocks{"end_rod",
                                                          "chorus_plant",
                                                          "chorus_flower",
                                                          "purpur_block",
                                                          "purpur_pillar",
                                                          "purpur_stairs",
                                                          "purpur_slab",
                                                          "purpur_slab",
                                                          "end_stone_bricks",
                                                          "beetroot",
                                                          "grass_path",
                                                          "end_gateway",
                                                          "repeating_command_block",
                                                          "chain_command_block",
                                                          "frosted_ice",
                                                          "magma",
                                                          "nether_wart_block",
                                                          "red_nether_brick",
                                                          "bone_block",
                                                          "structure_void",
                                                          "observer"};
        if (id <= 218)
            return "minecraft:" + std::string(blocks[id - 198]);
        if (id <= 234)
            return "minecraft:" + std::string(Colors[id - 219]) + "_shulker_box";
        if (id <= 250)
            return "minecraft:" + std::string(Colors[id - 235]) + "_glazed_terracotta";
        if (id <= 252)
            return "minecraft:" + std::string(Colors[meta]) + (id == 251 ? "_concrete" : "_concrete_powder");
        if (id == 255)
            return "minecraft:structure_block";
        return "minecraft:stone";
    }
    inline Properties BlockProperties(uint16_t state) {
        const int id = state >> 4, meta = state & 15;
        auto props = LegacyProperties(state);
        const auto add = [&](std::string key, std::string value) {
            props.emplace_back(std::move(key), std::move(value));
        };
        if (id == 202 || id == 216)
            add("pillar_axis", (meta & 12) == 4 ? "x" : (meta & 12) == 8 ? "z" : "y");
        const int face = (meta & 7) < 6 ? meta & 7 : 0;
        if (id == 198)
            add("facing_direction", std::to_string(block_direction::ReversedSide(face)));
        if (id == 137 || id == 210 || id == 211) {
            add("facing_direction", std::to_string(face));
            add("conditional_bit", (meta & 8) ? "1" : "0");
        }
        if (id >= 219 && id <= 234)
            add("facing_direction", std::to_string(face));
        if (id == 218) {
            add("facing_direction", block_direction::faces[face]);
            add("powered_bit", (meta & 8) ? "1" : "0");
        }
        if (id >= 235 && id <= 250) {
            add("facing_direction", std::to_string(block_direction::horizontal[meta & 3]));
        }
        if (id == 203) {
            constexpr int bedrockDirection[] = {0, 1, 2, 3};
            add("weirdo_direction", std::to_string(bedrockDirection[meta & 3]));
            add("upside_down_bit", (meta & 4) ? "1" : "0");
        }
        if (id == 205)
            add("top_slot_bit", (meta & 8) ? "1" : "0");
        if (id == 207)
            add("growth", std::to_string(std::min(meta * 2 + 1, 7)));
        return props;
    }
    inline std::string ItemName(int id, int damage) {
        if (id >= 198 && id <= 255)
            return BlockName(static_cast<uint16_t>((id << 4) | (damage & 15)));
        if (id == 355)
            return "minecraft:" + std::string(Colors[std::clamp(damage, 0, 15)]) + "_bed";
        constexpr std::array<std::string_view, 22> items{
            "chorus_fruit",  "popped_chorus_fruit", "beetroot",      "beetroot_seeds",
            "beetroot_soup", "dragon_breath",       "splash_potion", "spectral_arrow",
            "tipped_arrow",  "lingering_potion",    "shield",        "elytra",
            "spruce_boat",   "birch_boat",          "jungle_boat",   "acacia_boat",
            "dark_oak_boat", "totem_of_undying",    "shulker_shell", "",
            "iron_nugget",   "knowledge_book"};
        if (id >= 432 && id <= 453 && !items[id - 432].empty())
            return "minecraft:" + std::string(items[id - 432]);
        return java::ItemName(id, damage);
    }
}
