#pragma once
#include "network/java/BlockDirection.hpp"
#include <array>
#include <algorithm>
#include <cstdint>
#include "util/Java189BlockRules.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <utility>
namespace perlin::java {
    inline bool ShulkerBox(int id) {
        return id >= 219 && id <= 234;
    }
    // Legacy numeric registry. Translate into the shared renderer's modern block names.
    inline std::string LegacyBlock(uint16_t state) {
        static constexpr std::string_view names[] = {"air",
                                                     "stone",
                                                     "grass_block",
                                                     "dirt",
                                                     "cobblestone",
                                                     "oak_planks",
                                                     "oak_sapling",
                                                     "bedrock",
                                                     "flowing_water",
                                                     "water",
                                                     "flowing_lava",
                                                     "lava",
                                                     "sand",
                                                     "gravel",
                                                     "gold_ore",
                                                     "iron_ore",
                                                     "coal_ore",
                                                     "oak_log",
                                                     "oak_leaves",
                                                     "sponge",
                                                     "glass",
                                                     "lapis_ore",
                                                     "lapis_block",
                                                     "dispenser",
                                                     "sandstone",
                                                     "noteblock",
                                                     "bed",
                                                     "golden_rail",
                                                     "detector_rail",
                                                     "sticky_piston",
                                                     "web",
                                                     "short_grass",
                                                     "deadbush",
                                                     "piston",
                                                     "piston_arm_collision",
                                                     "white_wool",
                                                     "air",
                                                     "dandelion",
                                                     "poppy",
                                                     "brown_mushroom",
                                                     "red_mushroom",
                                                     "gold_block",
                                                     "iron_block",
                                                     "double_stone_block_slab",
                                                     "stone_block_slab",
                                                     "bricks",
                                                     "tnt",
                                                     "bookshelf",
                                                     "mossy_cobblestone",
                                                     "obsidian",
                                                     "torch",
                                                     "fire",
                                                     "mob_spawner",
                                                     "oak_stairs",
                                                     "chest",
                                                     "redstone_wire",
                                                     "diamond_ore",
                                                     "diamond_block",
                                                     "crafting_table",
                                                     "wheat",
                                                     "farmland",
                                                     "furnace",
                                                     "lit_furnace",
                                                     "standing_sign",
                                                     "wooden_door",
                                                     "ladder",
                                                     "rail",
                                                     "stone_stairs",
                                                     "wall_sign",
                                                     "lever",
                                                     "stone_pressure_plate",
                                                     "iron_door",
                                                     "wooden_pressure_plate",
                                                     "redstone_ore",
                                                     "lit_redstone_ore",
                                                     "unlit_redstone_torch",
                                                     "redstone_torch",
                                                     "stone_button",
                                                     "snow_layer",
                                                     "ice",
                                                     "snow",
                                                     "cactus",
                                                     "clay",
                                                     "reeds",
                                                     "jukebox",
                                                     "oak_fence",
                                                     "pumpkin",
                                                     "netherrack",
                                                     "soul_sand",
                                                     "glowstone",
                                                     "portal",
                                                     "lit_pumpkin",
                                                     "cake",
                                                     "unpowered_repeater",
                                                     "powered_repeater",
                                                     "white_stained_glass",
                                                     "trapdoor",
                                                     "monster_egg",
                                                     "stone_bricks",
                                                     "brown_mushroom_block",
                                                     "red_mushroom_block",
                                                     "iron_bars",
                                                     "glass_pane",
                                                     "melon_block",
                                                     "pumpkin_stem",
                                                     "melon_stem",
                                                     "vine",
                                                     "fence_gate",
                                                     "brick_stairs",
                                                     "stone_brick_stairs",
                                                     "mycelium",
                                                     "waterlily",
                                                     "nether_brick",
                                                     "nether_brick_fence",
                                                     "nether_brick_stairs",
                                                     "nether_wart",
                                                     "enchanting_table",
                                                     "brewing_stand",
                                                     "cauldron",
                                                     "end_portal",
                                                     "end_portal_frame",
                                                     "end_stone",
                                                     "dragon_egg",
                                                     "redstone_lamp",
                                                     "lit_redstone_lamp",
                                                     "double_wooden_slab",
                                                     "wooden_slab",
                                                     "cocoa",
                                                     "sandstone_stairs",
                                                     "emerald_ore",
                                                     "ender_chest",
                                                     "tripwire_hook",
                                                     "tripwire",
                                                     "emerald_block",
                                                     "spruce_stairs",
                                                     "birch_stairs",
                                                     "jungle_stairs",
                                                     "command_block",
                                                     "beacon",
                                                     "cobblestone_wall",
                                                     "flower_pot",
                                                     "carrots",
                                                     "potatoes",
                                                     "wooden_button",
                                                     "skull",
                                                     "anvil",
                                                     "trapped_chest",
                                                     "light_weighted_pressure_plate",
                                                     "heavy_weighted_pressure_plate",
                                                     "unpowered_comparator",
                                                     "powered_comparator",
                                                     "daylight_detector",
                                                     "redstone_block",
                                                     "quartz_ore",
                                                     "hopper",
                                                     "quartz_block",
                                                     "quartz_stairs",
                                                     "activator_rail",
                                                     "dropper",
                                                     "white_terracotta",
                                                     "white_stained_glass_pane",
                                                     "acacia_leaves",
                                                     "acacia_log",
                                                     "acacia_stairs",
                                                     "dark_oak_stairs",
                                                     "slime",
                                                     "barrier",
                                                     "iron_trapdoor",
                                                     "prismarine",
                                                     "sea_lantern",
                                                     "hay_block",
                                                     "white_carpet",
                                                     "hardened_clay",
                                                     "coal_block",
                                                     "packed_ice",
                                                     "sunflower",
                                                     "standing_banner",
                                                     "wall_banner",
                                                     "daylight_detector_inverted",
                                                     "red_sandstone",
                                                     "red_sandstone_stairs",
                                                     "double_stone_block_slab2",
                                                     "stone_block_slab2",
                                                     "spruce_fence_gate",
                                                     "birch_fence_gate",
                                                     "jungle_fence_gate",
                                                     "dark_oak_fence_gate",
                                                     "acacia_fence_gate",
                                                     "spruce_fence",
                                                     "birch_fence",
                                                     "jungle_fence",
                                                     "dark_oak_fence",
                                                     "acacia_fence",
                                                     "spruce_door",
                                                     "birch_door",
                                                     "jungle_door",
                                                     "acacia_door",
                                                     "dark_oak_door"};
        const unsigned id = state >> 4, meta = state & 15;
        if (id >= std::size(names))
            return "minecraft:stone";
        std::string n(names[id]);
        static constexpr std::string_view wood[] = {"oak", "spruce", "birch", "jungle", "acacia", "dark_oak"};
        static constexpr std::string_view colors[] = {
            "white",      "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
            "light_gray", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};
        if (id == 1) {
            static constexpr std::string_view v[] = {
                "stone",    "granite",          "polished_granite", "diorite", "polished_diorite",
                "andesite", "polished_andesite"};
            if (meta < std::size(v))
                n = v[meta];
        }
        if (id == 3) {
            if (meta == 1)
                n = "coarse_dirt";
            else if (meta == 2)
                n = "podzol";
        }
        if (id == 5 || id == 6) {
            unsigned i = meta & 7;
            if (i < std::size(wood))
                n = std::string(wood[i]) + (id == 5 ? "_planks" : "_sapling");
        }
        if (id == 17 || id == 18 || id == 161 || id == 162) {
            unsigned i = (meta & 3) + (id >= 161 ? 4 : 0);
            if (i < std::size(wood))
                n = std::string(wood[i]) + ((id == 17 || id == 162) ? "_log" : "_leaves");
        }
        if (id == 12 && meta == 1)
            n = "red_sand";
        if (id == 35 || id == 95 || id == 159 || id == 160 || id == 171)
            n = std::string(colors[meta]) + (id == 35    ? "_wool"
                                             : id == 95  ? "_stained_glass"
                                             : id == 159 ? "_terracotta"
                                             : id == 160 ? "_stained_glass_pane"
                                                         : "_carpet");
        if (id == 98) {
            static constexpr std::string_view v[] = {"stone_bricks", "mossy_stone_bricks",
                                                     "cracked_stone_bricks", "chiseled_stone_bricks"};
            if (meta < 4)
                n = v[meta];
        }
        if (id == 43 || id == 44) {
            static constexpr std::string_view v[] = {
                "smooth_stone_slab", "sandstone_slab",   "petrified_oak_slab", "cobblestone_slab",
                "brick_slab",        "stone_brick_slab", "nether_brick_slab",  "quartz_slab"};
            n = v[meta & 7];
            if (id == 43)
                n.insert(n.size() - 5, "_double");
        }
        if (id == 125 || id == 126) {
            n = std::string(wood[(meta & 7) < 6 ? (meta & 7) : 0]) + "_slab";
            if (id == 125)
                n.insert(n.size() - 5, "_double");
        }
        if (id == 181 || id == 182)
            n = id == 181 ? "red_sandstone_double_slab" : "red_sandstone_slab";
        if (id == 31)
            n = meta == 2 ? "fern" : meta == 1 ? "short_grass" : "deadbush";
        if (id == 38) {
            static constexpr std::string_view flowers[] = {"poppy",       "blue_orchid", "allium",
                                                           "azure_bluet", "red_tulip",   "orange_tulip",
                                                           "white_tulip", "pink_tulip",  "oxeye_daisy"};
            if (meta < 9)
                n = flowers[meta];
        }
        if (id == 24 || id == 179) {
            if (meta == 1)
                n = "chiseled_" + n;
            else if (meta == 2)
                n = "cut_" + n;
        }
        if (id == 168)
            n = meta == 1 ? "prismarine_bricks" : meta == 2 ? "dark_prismarine" : "prismarine";
        if (id == 19 && meta == 1)
            n = "wet_sponge";
        if (id == 45)
            n = "brick_block";
        if (id == 67)
            n = "stone_stairs";
        if (id == 86)
            n = "carved_pumpkin";
        if (id == 97) {
            static constexpr std::string_view v[] = {"infested_stone",
                                                     "infested_cobblestone",
                                                     "infested_stone_bricks",
                                                     "infested_mossy_stone_bricks",
                                                     "infested_cracked_stone_bricks",
                                                     "infested_chiseled_stone_bricks"};
            n = v[meta < 6 ? meta : 0];
        }
        if (id == 132)
            n = "trip_wire";
        if (id == 139 && meta == 1)
            n = "mossy_cobblestone_wall";
        if (id == 144)
            n = "skeleton_skull"; // type is supplied separately by S35 tile NBT
        if (id == 145)
            n = (meta >> 2) == 1 ? "chipped_anvil" : (meta >> 2) == 2 ? "damaged_anvil" : "anvil";
        if (id == 155)
            n = meta == 1 ? "chiseled_quartz_block" : meta >= 2 ? "quartz_pillar" : "quartz_block";
        if (id == 175) {
            static constexpr std::string_view v[] = {"sunflower",  "lilac",     "tall_grass",
                                                     "large_fern", "rose_bush", "peony"};
            n = v[(meta & 7) < 6 ? (meta & 7) : 0];
        }
        return "minecraft:" + n;
    }
    using Properties = std::vector<std::pair<std::string, std::string>>;
    inline Properties LegacyProperties(uint16_t state) {
        const int id = state >> 4, m = state & 15;
        Properties p;
        auto number = [&](const char* key, int value) {
            p.emplace_back(key, std::to_string(value));
        };
        auto text = [&](const char* key, const char* value) {
            p.emplace_back(key, value);
        };
        if (id == 17 || id == 162 || id == 170) {
            text("pillar_axis", (m & 12) == 4 ? "x" : (m & 12) == 8 ? "z" : "y");
        }
        if (id == 155 && m >= 2)
            text("pillar_axis", m == 3 ? "x" : m == 4 ? "z" : "y");
        if (id == 6)
            number("age_bit", (m >> 3) & 1);
        if (id == 18 || id == 161)
            number("persistent_bit", (m >> 2) & 1);
        if (id >= 8 && id <= 11)
            number("liquid_depth", m);
        switch (id) {
        case 53:
        case 67:
        case 108:
        case 109:
        case 114:
        case 128:
        case 134:
        case 135:
        case 136:
        case 156:
        case 163:
        case 164:
        case 180:
            number("weirdo_direction", m & 3);
            number("upside_down_bit", (m >> 2) & 1);
            text("corner", "none");
            break;
        case 26:
            number("direction", m & 3);
            number("occupied_bit", (m >> 2) & 1);
            number("head_piece_bit", (m >> 3) & 1);
            break;
        case 43:
        case 125:
        case 181:
            text("vertical_half", "bottom");
            break;
        case 44:
        case 126:
        case 182:
            number("top_slot_bit", (m >> 3) & 1);
            text("vertical_half", (m & 8) ? "top" : "bottom");
            break;
        case 23:
        case 54:
        case 61:
        case 62:
        case 65:
        case 68:
        case 130:
        case 146:
        case 158:
            number("facing_direction", m & 7);
            if (id == 23 || id == 158)
                number("triggered_bit", (m >> 3) & 1);
            if ((m & 7) >= 2 && (m & 7) <= 5) {
                text("cardinal_direction", block_direction::faces[m & 7]);
            }
            break;
        case 29:
        case 33:
        case 34: // Bedrock numbers the sideways faces of a piston the other way round.
            number("facing_direction", block_direction::ReversedSide(m & 7));
            break;
        case 144:
            number("facing_direction", m & 7);
            break;
        case 77:
        case 143: {
            static constexpr int faces[] = {0, 5, 4, 3, 2, 1, 1, 1};
            number("facing_direction", faces[m & 7]);
            number("button_pressed_bit", (m >> 3) & 1);
            break;
        }
        case 27:
        case 28:
        case 157:
            number("rail_direction", m & 7);
            number("rail_data_bit", (m >> 3) & 1);
            break;
        case 66:
            number("rail_direction", m);
            break;
        case 51:
            number("age", m);
            break;
        case 69: {
            static constexpr const char* d[] = {
                "down_east_west", "east",           "west",         "south",
                "north",          "up_north_south", "up_east_west", "down_north_south"};
            text("lever_direction", d[m & 7]);
            number("open_bit", (m >> 3) & 1);
            break;
        }
        case 86:
        case 91:
        case 107:
        case 183:
        case 184:
        case 185:
        case 186:
        case 187: {
            text("cardinal_direction", block_direction::Cardinal(m));
            if (id != 86 && id != 91) {
                number("open_bit", (m >> 2) & 1);
                number("in_wall_bit", 0);
            }
            break;
        }
        case 93:
        case 94:
        case 149:
        case 150: {
            static constexpr const char* d[] = {"north", "east", "south", "west"};
            text("cardinal_direction", d[m & 3]);
            if (id == 93 || id == 94)
                number("repeater_delay", (m >> 2) & 3);
            else {
                number("output_lit_bit", id == 150 || (m & 8));
                number("output_subtract_bit", (m >> 2) & 1);
            }
            break;
        }
        case 90:
            if (m == 1 || m == 2)
                text("portal_axis", m == 1 ? "x" : "z");
            break;
        case 92:
            number("bite_counter", std::min(m, 6));
            break;
        case 106:
            number("vine_direction_bits", m);
            break;
        case 115:
            number("age", std::min(m, 3));
            break;
        case 120: {
            text("cardinal_direction", block_direction::Cardinal(m));
            number("end_portal_eye_bit", (m >> 2) & 1);
            break;
        }
        case 127:
            number("direction", m & 3);
            number("age", std::min(m >> 2, 2));
            break;
        case 131:
            number("direction", m & 3);
            number("attached_bit", (m >> 2) & 1);
            number("powered_bit", (m >> 3) & 1);
            break;
        case 154:
            number("facing_direction", (m & 7) == 1 || (m & 7) > 5 ? 0 : m & 7);
            number("toggle_bit", (m >> 3) & 1);
            break;
        case 132:
            number("attached_bit", (m >> 2) & 1);
            number("powered_bit", m & 1);
            number("disarmed_bit", (m >> 3) & 1);
            break;
        case 145: {
            text("cardinal_direction", block_direction::Cardinal(m));
            break;
        }
        case 151:
        case 178:
            number("redstone_signal", m);
            break;
        case 175:
            number("upper_block_bit", (m >> 3) & 1);
            break;
        case 50:
        case 75:
        case 76: { // Bedrock names the side the torch hangs on: a Java east-facing wall torch is "west".
            static constexpr const char* d[] = {"unknown", "west", "east", "north", "south", "top"};
            if (m < 6)
                text("torch_facing_direction", d[m]);
            break;
        }
        case 63:
        case 176:
            number("ground_sign_direction", m);
            break;
        case 177:
            number("facing_direction", m & 7);
            break;
        case 78:
            number("height", m & 7);
            number("layers", (m & 7) + 1);
            break;
        case 59:
        case 104:
        case 105:
        case 141:
        case 142:
            number("growth", m & 7);
            break;
        case 60:
            number("moisturized_amount", m & 7);
            break;
        case 55:
            number("redstone_signal", m);
            break;
        case 70:
        case 72:
            number("redstone_signal", m ? 15 : 0);
            break;
        case 147:
        case 148:
            number("redstone_signal", m);
            break;
        case 64:
        case 71:
        case 193:
        case 194:
        case 195:
        case 196:
        case 197:
            number("upper_block_bit", (m >> 3) & 1);
            if (m & 8)
                number("door_hinge_bit", m & 1);
            else {
                number("direction", m & 3);
                number("open_bit", (m >> 2) & 1);
            }
            break;
        case 96:
        case 167:
            number("direction", 3 - (m & 3));
            number("open_bit", (m >> 2) & 1);
            number("upside_down_bit", (m >> 3) & 1);
            break;

        default:
            break;
        }
        return p;
    }
    inline bool ContextualBlock(uint16_t state) {
        using namespace physics::java189;
        static constexpr auto contextual = [] {
            std::array<bool, 256> ids{};
            for (int id = 0; id < 256; id++)
                ids[id] = Stair(id) || Door(id) || Fence(id) || Pane(id) || Gate(id) || id == 139 ||
                          id == 51 || id == 175;
            return ids;
        }();
        const auto id = static_cast<size_t>(BlockId(state));
        return id < contextual.size() && contextual[id];
    }
    // Avoid constructing block names and property strings on a cache hit.
    using AppearanceKey = std::array<uint16_t, 7>;
    struct AppearanceKeyHash {
        size_t operator()(const AppearanceKey& key) const noexcept {
            uint64_t hash = 0;
            for (const auto state : key)
                hash = (hash ^ state) * 0x9e3779b97f4a7c15ull;
            return static_cast<size_t>(hash ^ (hash >> 32));
        }
    };
    template <class Get>
    AppearanceKey LegacyAppearanceKey(uint16_t state, const Get& at,
                                      physics::java189::ConnectionRule joins = physics::java189::Connects) {
        using namespace physics::java189;
        AppearanceKey key{};
        key[0] = state;
        const int id = BlockId(state), m = Meta(state);
        const auto horizontal = [&](const auto& normalize) {
            key[1] = normalize(at(-1, 0, 0));
            key[2] = normalize(at(1, 0, 0));
            key[3] = normalize(at(0, 0, -1));
            key[4] = normalize(at(0, 0, 1));
        };
        if (Stair(id))
            horizontal([](uint16_t raw) -> uint16_t {
                return Stair(BlockId(raw)) ? 53 * 16 + (Meta(raw) & 7) : 0;
            });
        else if (Door(id)) {
            if (m & 8) {
                const auto low = at(0, -1, 0);
                if (BlockId(low) == id && !(Meta(low) & 8))
                    key[6] = low;
            } else {
                const auto up = at(0, 1, 0);
                if (BlockId(up) == id && (Meta(up) & 8))
                    key[5] = id * 16 + (Meta(up) & 9);
            }
        } else if (Fence(id) || Pane(id) || id == 139) {
            horizontal([&](uint16_t raw) -> uint16_t {
                return joins(id, BlockId(raw)) ? 16 : 0;
            });
            if (id == 139)
                key[5] = BlockId(at(0, 1, 0)) ? 16 : 0;
        } else if (id == 51) {
            const auto burn = [](uint16_t raw) -> uint16_t {
                return FireConnects(BlockId(raw)) ? 5 * 16 : 0;
            };
            horizontal(burn);
            key[5] = burn(at(0, 1, 0));
        } else if (Gate(id)) {
            const auto wall = [](uint16_t raw) -> uint16_t {
                return BlockId(raw) == 139 ? 139 * 16 : 0;
            };
            if (m & 1) {
                key[3] = wall(at(0, 0, -1));
                key[4] = wall(at(0, 0, 1));
            } else {
                key[1] = wall(at(-1, 0, 0));
                key[2] = wall(at(1, 0, 0));
            }
        } else if (id == 175 && (m & 8)) {
            const auto low = at(0, -1, 0);
            if (BlockId(low) == 175 && !(Meta(low) & 8))
                key[6] = low;
        }
        return key;
    }
    inline void Property(Properties& p, const char* key, std::string value) {
        for (auto& v : p)
            if (v.first == key) {
                v.second = std::move(value);
                return;
            }
        p.emplace_back(key, std::move(value));
    }
    // Resolve the renderer state from the same legacy neighbors as collision.
    // The server sends neither stair shape nor fence arms in protocol 47.
    template <class Get> std::pair<std::string, Properties> LegacyAppearance(uint16_t state, const Get& at) {
        using namespace physics::java189;
        const int id = BlockId(state), m = Meta(state);
        auto name = LegacyBlock(state);
        auto p = LegacyProperties(state);
        auto set = [&](const char* k, std::string v) {
            Property(p, k, std::move(v));
        };
        auto bit = [&](const char* k, bool v) {
            set(k, v ? "1" : "0");
        };
        if (Stair(id)) {
            const auto facing = stairDir[m & 3];
            const auto compatible = [&](uint16_t n) {
                return Stair(BlockId(n)) && ((Meta(n) ^ m) & 4) == 0;
            };
            const auto same = [&](Horizontal d) {
                auto n = at(d.x, 0, d.z);
                return compatible(n) && ((Meta(n) ^ m) & 3) == 0;
            };
            const auto front = at(facing.x, 0, facing.z), back = at(-facing.x, 0, -facing.z);
            const auto f = stairDir[Meta(front) & 3], b = stairDir[Meta(back) & 3];
            const auto left = [&](Horizontal v) {
                return v.x == facing.z && v.z == -facing.x;
            };
            if (compatible(front) && Perpendicular(facing, f) && !same(Neg(f)))
                set("corner", left(f) ? "outer_left" : "outer_right");
            else if (compatible(back) && Perpendicular(facing, b) && !same(b))
                set("corner", left(b) ? "inner_left" : "inner_right");
        } else if (Door(id)) {
            auto low = (m & 8) ? at(0, -1, 0) : state, up = (m & 8) ? state : at(0, 1, 0);
            const int l = BlockId(low) == id && !(Meta(low) & 8) ? Meta(low) : 0;
            const int u = BlockId(up) == id && (Meta(up) & 8) ? Meta(up) : 8;
            set("cardinal_direction", block_direction::Cardinal(l));
            bit("open_bit", l & 4);
            bit("door_hinge_bit", u & 1);
        } else if (Fence(id) || Pane(id) || id == 139) {
            const auto connects = [&](int other) {
                return Connects(id, other);
            };
            bool n = connects(BlockId(at(0, 0, -1))), e = connects(BlockId(at(1, 0, 0))),
                 s = connects(BlockId(at(0, 0, 1))), w = connects(BlockId(at(-1, 0, 0)));
            if (Pane(id) && !n && !e && !s && !w)
                n = e = s = w = true;
            if (id == 139) {
                set("wall_connection_type_north", n ? "short" : "none");
                set("wall_connection_type_east", e ? "short" : "none");
                set("wall_connection_type_south", s ? "short" : "none");
                set("wall_connection_type_west", w ? "short" : "none");
                bit("wall_post_bit",
                    !((n && s && !e && !w) || (e && w && !n && !s)) || BlockId(at(0, 1, 0)) != 0);
            } else {
                bit("connection_north", n);
                bit("connection_east", e);
                bit("connection_south", s);
                bit("connection_west", w);
            }
        } else if (Gate(id)) {
            bit("in_wall_bit", (m & 1) ? BlockId(at(0, 0, -1)) == 139 || BlockId(at(0, 0, 1)) == 139
                                       : BlockId(at(-1, 0, 0)) == 139 || BlockId(at(1, 0, 0)) == 139);
        } else if (id == 51) {
            const auto burn = [](int b) {
                return FireConnects(b);
            };
            bit("connection_north", burn(BlockId(at(0, 0, -1))));
            bit("connection_east", burn(BlockId(at(1, 0, 0))));
            bit("connection_south", burn(BlockId(at(0, 0, 1))));
            bit("connection_west", burn(BlockId(at(-1, 0, 0))));
            bit("connection_up", burn(BlockId(at(0, 1, 0))));
        } else if (id == 175 && (m & 8)) {
            auto low = at(0, -1, 0);
            if (BlockId(low) == 175 && !(Meta(low) & 8))
                name = LegacyBlock(low);
        }
        return {std::move(name), std::move(p)};
    }
    inline std::pair<std::string, Properties> LegacyAppearance(const AppearanceKey& key) {
        return LegacyAppearance(key[0], [&](int x, int y, int z) -> uint16_t {
            if (x < 0)
                return key[1];
            if (x > 0)
                return key[2];
            if (z < 0)
                return key[3];
            if (z > 0)
                return key[4];
            if (y > 0)
                return key[5];
            if (y < 0)
                return key[6];
            return key[0];
        });
    }
}
