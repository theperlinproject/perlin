#include "world/movement/java/1.20.1/Physics.hpp"
#include "client/systems/blocks/BlockPassability.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "world/movement/VoxelShapes.hpp"
#include "world/movement/java/1.8.9/Collision.hpp"
#include "world/movement/java/1.12.2/Collision.hpp"
#include "network/java/JavaVersions.hpp"
#include "world/movement/BambooShape.hpp"
#include "client/systems/blocks/BlockGeometry.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "client/systems/blocks/BlockLibrary.hpp"
#include "util/Paths.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <string>

namespace perlin {
    namespace collision {
        bool Passable(const std::string& n) {
            static const char* const exact[] = {"short_grass",
                                                "tallgrass",
                                                "tall_grass",
                                                "fern",
                                                "large_fern",
                                                "double_plant",
                                                "yellow_flower",
                                                "red_flower",
                                                "dandelion",
                                                "poppy",
                                                "blue_orchid",
                                                "allium",
                                                "azure_bluet",
                                                "red_tulip",
                                                "orange_tulip",
                                                "white_tulip",
                                                "pink_tulip",
                                                "oxeye_daisy",
                                                "cornflower",
                                                "lily_of_the_valley",
                                                "wither_rose",
                                                "torchflower",
                                                "pitcher_plant",
                                                "pitcher_crop",
                                                "sunflower",
                                                "lilac",
                                                "rose_bush",
                                                "peony",
                                                "brown_mushroom",
                                                "red_mushroom",
                                                "crimson_fungus",
                                                "warped_fungus",
                                                "crimson_roots",
                                                "warped_roots",
                                                "nether_sprouts",
                                                "hanging_roots",
                                                "glow_lichen",
                                                "vine",
                                                "weeping_vines",
                                                "twisting_vines",
                                                "cave_vines",
                                                "cave_vines_body_with_berries",
                                                "cave_vines_head_with_berries",
                                                "reeds",
                                                "sugar_cane",
                                                "bamboo_sapling",
                                                "wheat",
                                                "carrots",
                                                "potatoes",
                                                "beetroot",
                                                "melon_stem",
                                                "pumpkin_stem",
                                                "sweet_berry_bush",
                                                "nether_wart",
                                                "lever",
                                                "tripwire",
                                                "tripwire_hook",
                                                "string",
                                                "redstone_wire",
                                                "fire",
                                                "soul_fire",
                                                "dead_bush",
                                                "deadbush",
                                                "light_block",
                                                "structure_void",
                                                "portal",
                                                "end_portal",
                                                "end_gateway",
                                                "item_frame",
                                                "glow_frame",
                                                "sculk_vein",
                                                "powder_snow",
                                                "sea_pickle",
                                                "pink_petals",
                                                "wildflowers",
                                                "leaf_litter",
                                                "short_dry_grass",
                                                "tall_dry_grass",
                                                "firefly_bush",
                                                "bush",
                                                "cactus_flower",
                                                "end_rod",
                                                "chain",
                                                "lantern",
                                                "soul_lantern",
                                                "bell",
                                                "candle",
                                                "turtle_egg",
                                                "pointed_dripstone",
                                                "flower_pot",
                                                "mangrove_propagule",
                                                "spore_blossom",
                                                "big_dripleaf_stem",
                                                "small_dripleaf_block",
                                                "sniffer_egg",
                                                "frog_spawn",
                                                "cocoa",
                                                "hay_block_none",
                                                "rail",
                                                "golden_rail",
                                                "detector_rail",
                                                "activator_rail",
                                                "torch",
                                                "redstone_torch",
                                                "soul_torch",
                                                "copper_torch",
                                                "unlit_redstone_torch",
                                                "colored_torch_rg",
                                                "colored_torch_bp",
                                                "underwater_torch",
                                                "coral",
                                                "brewing_stand",
                                                "snow_none",
                                                "heavy_core_none",
                                                "air",
                                                "cave_air",
                                                "void_air"};
            for (const char* e : exact)
                if (n == e)
                    return true;
            if (n.starts_with("light_block") || n == "piston_arm_collision" ||
                n == "sticky_piston_arm_collision")
                return true;
            return n.ends_with("_sapling") || n.ends_with("sapling") || n.ends_with("_pressure_plate") ||
                   n.ends_with("_button") || n == "stone_button" || n.ends_with("_sign") ||
                   n.ends_with("_banner") || n == "standing_banner" || n == "wall_banner" ||
                   n.ends_with("_coral") || n.ends_with("_coral_fan") || n.ends_with("_coral_wall_fan") ||
                   n.ends_with("_skull") || n.ends_with("_head") || n == "skull" || n.ends_with("_torch") ||
                   n.ends_with("_candle") || n.ends_with("_roots") || n.ends_with("_wall_hanging_sign") ||
                   n.ends_with("hanging_sign") || n.ends_with("_fungus") || n.ends_with("_vines") ||
                   n.ends_with("_stem_none") || n.ends_with("_rail");
        }
    }

    using physics::BlockShape;
    using physics::Box;
    namespace {
        struct SelectionTable {
            struct Shape {
                uint8_t pick = 1;
                std::vector<physics::Box> boxes;
            };
            std::vector<Shape> shapes;
            std::unordered_map<int32_t, uint16_t> byHash;
        };

        const SelectionTable& Selections() {
            static const SelectionTable table = [] {
                SelectionTable t;
                std::string raw;
                if (!resources::Read(resources::path::kBlockSelection, raw) || raw.size() < 12 ||
                    std::memcmp(raw.data(), "SEL2", 4) != 0)
                    return t;
                const uint8_t* d = reinterpret_cast<const uint8_t*>(raw.data());
                uint32_t shapeCount, recordCount;
                std::memcpy(&shapeCount, d + 4, 4);
                std::memcpy(&recordCount, d + 8, 4);
                size_t p = 12;
                const auto have = [&](size_t n) {
                    return p + n <= raw.size();
                };
                t.shapes.reserve(shapeCount);
                for (uint32_t i = 0; i < shapeCount && have(2); i++) {
                    SelectionTable::Shape s;
                    s.pick = d[p++];
                    const int n = d[p++];
                    if (!have(static_cast<size_t>(n) * 24 + 1))
                        return t;
                    for (int b = 0; b < n; b++, p += 24) {
                        float v[6];
                        std::memcpy(v, d + p, 24);
                        s.boxes.push_back({v[0], v[1], v[2], v[3], v[4], v[5]});
                    }
                    if (d[p++])
                        p += 24;
                    t.shapes.push_back(std::move(s));
                }
                t.byHash.reserve(recordCount);
                for (uint32_t i = 0; i < recordCount && have(6); i++, p += 6) {
                    uint32_t hash;
                    uint16_t idx;
                    std::memcpy(&hash, d + p, 4);
                    std::memcpy(&idx, d + p + 4, 2);
                    t.byHash.emplace(static_cast<int32_t>(hash), idx);
                }
                return t;
            }();
            return table;
        }
    }

    physics::bds::ScaffoldingCell LevelCollision::ClimberCell(int x, int y, int z) const {
        using Cell = physics::bds::ScaffoldingCell;
        bool loaded = false;
        const auto id = level.GetBlock(x, y, z, loaded);
        if (!loaded || id == 0)
            return Cell::Air;
        const auto name = BlockPalette::Instance().Name(id);
        if (name == "minecraft:scaffolding" || name == "scaffolding")
            return Cell::Scaffold;
        if (name == "minecraft:powder_snow" || name == "powder_snow")
            return Cell::PowderSnow;
        if (name == "minecraft:air" || name == "air")
            return Cell::Air;
        if (name == "minecraft:water" || name == "water" || name == "minecraft:flowing_water" ||
            name == "flowing_water")
            return Cell::Water;
        return Cell::Other;
    }

    bool LevelCollision::Selection(int x, int y, int z, std::vector<physics::Box>& out) const {
        out.clear();
        if (level.JavaProtocol() == static_cast<uint32_t>(java::Version::Release1201)) {
            if (const auto states = level.JavaStatesSnapshot(x >> 4, z >> 4)) {
                const auto state = states->WireState(x, y, z);
                if (state != UINT16_MAX) {
                    out = physics::java1201::Selection(state, x, z);
                    return !out.empty();
                }
            }
        }
        if (const auto raw = level.GetJavaBlock(x, y, z)) {
            using namespace physics::java189;
            const int legacy = BlockId(*raw), meta = Meta(*raw);
            if (legacy == 0 || (legacy >= 8 && legacy <= 11))
                return false;
            if (legacy == 78) {
                out.push_back({0, 0, 0, 1, (1 + (meta & 7)) / 8., 1});
                return true;
            }
            if (legacy == 60) {
                out.push_back({0, 0, 0, 1, .9375, 1});
                return true;
            }
            if (level.JavaProtocol() == static_cast<uint32_t>(java::Version::Release1122) &&
                (legacy == 65 || legacy == 111 || Pane(legacy) || legacy == 198 || legacy == 203 ||
                 legacy == 205 || legacy == 208)) {
                auto shape = physics::java1122::Collision(*raw, x, y, z, [&](int bx, int by, int bz) {
                    return level.GetJavaBlock(bx, by, bz).value_or(0);
                });
                out = std::move(shape.boxes);
                return !out.empty();
            }
            if (Stair(legacy) || Door(legacy) || Fence(legacy) || Gate(legacy) || Pane(legacy) ||
                legacy == 139 || legacy == 44 || legacy == 126 || legacy == 182 || legacy == 96 ||
                legacy == 167 || legacy == 65) {
                auto shape = LegacyCollision(*raw, x, y, z, [&](int bx, int by, int bz) {
                    return level.GetJavaBlock(bx, by, bz).value_or(0);
                });
                for (auto box : shape.boxes) {
                    box.y1 = std::min(box.y1, 1.0);
                    out.push_back(box);
                }
                if (!out.empty())
                    return true;
            }
        }
        bool loaded = false;
        const uint16_t id = level.GetBlock(x, y, z, loaded);
        if (!loaded || id == 0)
            return false;
        // Water and lava are never targeted like blocks (they cannot be mined or placed against), whatever
        // selection shape a server or table gives them; aiming at fluids is the caller's FluidAim.
        if (QueryMain(x, y, z).fluid != 0)
            return false;
        const Info& info = Lookup(id, blocks);
        if (info.selectionDefined) {
            out = info.selection;
            if (info.selectionUsesOffset) {
                const auto offset = info.shape.OffsetAt(x, y, z);
                for (auto& box : out)
                    box = box.Offset(offset.x, offset.y, offset.z);
            }
            return !out.empty();
        }
        if (info.kind == Kind::Plain || info.kind == Kind::Door) {
            const SelectionTable& t = Selections();
            auto it = t.byHash.find(BlockPalette::Instance().NetworkId(id));
            if (it == t.byHash.end())
                it = t.byHash.find(BlockPalette::Instance().CurrentHash(id));
            if (it != t.byHash.end()) {
                const SelectionTable::Shape& s = t.shapes[it->second];
                if (s.pick != 1 || s.boxes.empty())
                    return false;
                out = s.boxes;
                return true;
            }
        }
        const physics::BlockShape shape = QueryMain(x, y, z);
        if (shape.Empty()) {
            out.push_back({0, 0, 0, 1, 1, 1});
            return true;
        }
        for (physics::Box box : shape.boxes) {
            if (info.kind == Kind::Fence || info.kind == Kind::Wall)
                box.y1 = std::min(box.y1, 1.0);
            out.push_back(box);
        }
        return true;
    }

    const physics::BlockShape& LevelCollision::ShapeOf(uint16_t id) {
        return Lookup(id, nullptr).shape;
    }

}
