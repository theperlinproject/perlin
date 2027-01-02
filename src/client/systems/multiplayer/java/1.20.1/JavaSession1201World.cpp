#include "network/java/BlockDirection.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/mods/ActorWatch.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/java/JavaPlayState.hpp"
#include "util/Log.hpp"
#include <chrono>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace perlin {
    namespace {
        auto LegacyStates() {
            std::unordered_map<std::string, uint16_t> result;
            for (uint16_t i = 0; i < 198 * 16; i++)
                result.try_emplace(java::LegacyBlock(i), i);
            result["minecraft:cave_air"] = 0;
            result["minecraft:void_air"] = 0;
            result["minecraft:grass"] = 31 * 16 + 1;
            return result;
        }

        using Props = std::vector<std::pair<std::string, std::string>>;

        // Java 1.20.1 block names that Bedrock spells differently.
        std::string_view BedrockName(std::string_view java) {
            static const std::unordered_map<std::string_view, std::string_view> renames = {
                {"minecraft:flowering_azalea_leaves", "minecraft:azalea_leaves_flowered"},
                {"minecraft:note_block", "minecraft:noteblock"},
                {"minecraft:powered_rail", "minecraft:golden_rail"},
                {"minecraft:cobweb", "minecraft:web"},
                {"minecraft:grass", "minecraft:short_grass"},
                {"minecraft:dead_bush", "minecraft:deadbush"},
                {"minecraft:tall_seagrass", "minecraft:seagrass"},
                {"minecraft:piston_head", "minecraft:piston_arm_collision"},
                {"minecraft:moving_piston", "minecraft:moving_block"},
                {"minecraft:wall_torch", "minecraft:torch"},
                {"minecraft:soul_wall_torch", "minecraft:soul_torch"},
                {"minecraft:spawner", "minecraft:mob_spawner"},
                {"minecraft:oak_sign", "minecraft:standing_sign"},
                {"minecraft:dark_oak_sign", "minecraft:darkoak_standing_sign"},
                {"minecraft:oak_wall_sign", "minecraft:wall_sign"},
                {"minecraft:dark_oak_wall_sign", "minecraft:darkoak_wall_sign"},
                {"minecraft:oak_pressure_plate", "minecraft:wooden_pressure_plate"},
                {"minecraft:oak_door", "minecraft:wooden_door"},
                {"minecraft:oak_trapdoor", "minecraft:trapdoor"},
                {"minecraft:oak_fence_gate", "minecraft:fence_gate"},
                {"minecraft:oak_button", "minecraft:wooden_button"},
                {"minecraft:cobblestone_stairs", "minecraft:stone_stairs"},
                {"minecraft:prismarine_brick_stairs", "minecraft:prismarine_bricks_stairs"},
                {"minecraft:end_stone_brick_stairs", "minecraft:end_brick_stairs"},
                {"minecraft:snow_block", "minecraft:snow"},
                {"minecraft:sugar_cane", "minecraft:reeds"},
                {"minecraft:nether_portal", "minecraft:portal"},
                {"minecraft:jack_o_lantern", "minecraft:lit_pumpkin"},
                {"minecraft:chain", "minecraft:iron_chain"},
                {"minecraft:melon", "minecraft:melon_block"},
                {"minecraft:attached_pumpkin_stem", "minecraft:pumpkin_stem"},
                {"minecraft:attached_melon_stem", "minecraft:melon_stem"},
                {"minecraft:lily_pad", "minecraft:waterlily"},
                {"minecraft:nether_bricks", "minecraft:nether_brick"},
                {"minecraft:water_cauldron", "minecraft:cauldron"},
                {"minecraft:lava_cauldron", "minecraft:cauldron"},
                {"minecraft:powder_snow_cauldron", "minecraft:cauldron"},
                {"minecraft:nether_quartz_ore", "minecraft:quartz_ore"},
                {"minecraft:slime_block", "minecraft:slime"},
                {"minecraft:terracotta", "minecraft:hardened_clay"},
                {"minecraft:stone_slab", "minecraft:normal_stone_slab"},
                {"minecraft:end_stone_bricks", "minecraft:end_bricks"},
                {"minecraft:beetroots", "minecraft:beetroot"},
                {"minecraft:dirt_path", "minecraft:grass_path"},
                {"minecraft:magma_block", "minecraft:magma"},
                {"minecraft:red_nether_bricks", "minecraft:red_nether_brick"},
                {"minecraft:shulker_box", "minecraft:undyed_shulker_box"},
                {"minecraft:light_gray_glazed_terracotta", "minecraft:silver_glazed_terracotta"},
                {"minecraft:kelp_plant", "minecraft:kelp"},
                {"minecraft:void_air", "minecraft:air"},
                {"minecraft:cave_air", "minecraft:air"},
                {"minecraft:weeping_vines_plant", "minecraft:weeping_vines"},
                {"minecraft:twisting_vines_plant", "minecraft:twisting_vines"},
                {"minecraft:waxed_copper_block", "minecraft:waxed_copper"},
                {"minecraft:cave_vines_plant", "minecraft:cave_vines"},
                {"minecraft:big_dripleaf_stem", "minecraft:big_dripleaf"},
                {"minecraft:small_dripleaf", "minecraft:small_dripleaf_block"},
                {"minecraft:rooted_dirt", "minecraft:dirt_with_roots"},
                {"minecraft:frogspawn", "minecraft:frog_spawn"},
                {"minecraft:light", "minecraft:light_block_15"},
            };
            if (const auto it = renames.find(java); it != renames.end())
                return it->second;
            return java;
        }

        // Blocks that can face anywhere list north, east, south, west, up, down.
        constexpr int kFacing6[] = {2, 5, 3, 4, 1, 0};

        bool EndsWith(std::string_view s, std::string_view suffix) {
            return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
        }

        // Decodes the properties that decide how a block looks for families whose
        // ordering is fixed by their Java property definitions. Returns false when the
        // block should keep the older collision-state based resolution.
        bool DecodeAppearance(std::string_view java, uint32_t off, uint32_t count, std::string& name,
                              Props& props) {
            static constexpr const char* kHorizontal[] = {"north", "south", "west", "east"};
            static constexpr int kFacing[] = {2, 3, 4, 5}; // Bedrock facing_direction
            static constexpr const char* kAxis[] = {"x", "y", "z"};
            name = std::string(BedrockName(java));
            // These states use the same six-facing order with a trailing boolean.
            if (count == 12 && off < count) {
                struct FacingState {
                    std::string_view block;
                    const char* flag;
                    bool namedFace;
                };
                static constexpr FacingState states[] = {
                    {"minecraft:observer", "powered_bit", true},
                    {"minecraft:barrel", "open_bit", false},
                    {"minecraft:dispenser", "triggered_bit", false},
                    {"minecraft:dropper", "triggered_bit", false},
                };
                for (const auto& state : states) {
                    if (java != state.block)
                        continue;
                    const int face = kFacing6[off / 2];
                    props = {{"facing_direction", state.namedFace ? perlin::java::block_direction::faces[face]
                                                                  : std::to_string(face)},
                             {state.flag, off % 2 == 0 ? "1" : "0"}};
                    return true;
                }
            }
            if (java == "minecraft:end_rod" && count == 6 && off < 6) {
                const int face = kFacing6[off];
                props = {
                    {"facing_direction", std::to_string(perlin::java::block_direction::ReversedSide(face))}};
                return true;
            }
            // extended, facing (6) and facing (6), short, type
            const bool pistonHead = java == "minecraft:piston_head" && count == 24;
            if (pistonHead ||
                ((java == "minecraft:piston" || java == "minecraft:sticky_piston") && count == 12)) {
                const int face = kFacing6[pistonHead ? off / 4 : off % 6];
                if (pistonHead && off % 2 == 1)
                    name = "minecraft:sticky_piston_arm_collision";
                props = {
                    {"facing_direction", std::to_string(perlin::java::block_direction::ReversedSide(face))}};
                return true;
            }
            const bool pillarName = EndsWith(java, "_log") || EndsWith(java, "_wood") ||
                                    EndsWith(java, "_stem") || EndsWith(java, "_hyphae") ||
                                    java == "minecraft:basalt" || java == "minecraft:polished_basalt" ||
                                    java == "minecraft:deepslate" || java == "minecraft:bone_block" ||
                                    java == "minecraft:hay_block" || java == "minecraft:purpur_pillar" ||
                                    java == "minecraft:quartz_pillar" || java == "minecraft:bamboo_block" ||
                                    java == "minecraft:stripped_bamboo_block" ||
                                    java == "minecraft:muddy_mangrove_roots" || EndsWith(java, "_froglight");
            if (pillarName && count == 3) { // axis
                props = {{"pillar_axis", kAxis[off]}};
                return true;
            }
            if (java == "minecraft:chain" && count == 6) { // axis, waterlogged
                props = {{"pillar_axis", kAxis[off / 2]}};
                return true;
            }
            if (EndsWith(java, "_glazed_terracotta") && count == 4) { // facing
                props = {{"facing_direction", std::to_string(kFacing[off])}};
                return true;
            }
            if ((java == "minecraft:carved_pumpkin" || java == "minecraft:jack_o_lantern") && count == 4) {
                props = {{"cardinal_direction", kHorizontal[off]}};
                return true;
            }
            // Bedrock names the wall a torch hangs on; Java names the way it faces, so a Java
            // east-facing wall torch is Bedrock "west" (as in LegacyProperties for 1.8.9).
            static constexpr const char* kTorchSide[] = {"south", "north", "east", "west"};
            if ((java == "minecraft:wall_torch" || java == "minecraft:soul_wall_torch") && count == 4) {
                props = {{"torch_facing_direction", kTorchSide[off]}};
                return true;
            }
            if (java == "minecraft:redstone_wall_torch" && count == 8) { // facing, lit
                name = off % 2 == 0 ? "minecraft:redstone_torch" : "minecraft:unlit_redstone_torch";
                props = {{"torch_facing_direction", kTorchSide[off / 2]}};
                return true;
            }
            if (EndsWith(java, "_button") && count == 24) { // face, facing, powered
                const uint32_t face = off / 8, facing = (off / 2) % 4;
                const int direction = face == 0 ? 1 : face == 2 ? 0 : kFacing[facing];
                props = {{"facing_direction", std::to_string(direction)},
                         {"button_pressed_bit", off % 2 == 0 ? "1" : "0"}};
                return true;
            }
            if (EndsWith(java, "_wall") && count == 324) { // east, north, south, up, waterlogged, west
                static constexpr const char* kSide[] = {"none", "short", "tall"};
                props = {{"wall_connection_type_east", kSide[(off / 108) % 3]},
                         {"wall_connection_type_north", kSide[(off / 36) % 3]},
                         {"wall_connection_type_south", kSide[(off / 12) % 3]},
                         {"wall_post_bit", (off / 6) % 2 == 0 ? "1" : "0"},
                         {"wall_connection_type_west", kSide[off % 3]}};
                return true;
            }
            // Redstone diodes: Bedrock stores the opposite side to Java's facing (the legacy
            // table maps 1.8.9 metadata the same way).
            static constexpr const char* kOpposite[] = {"south", "north", "east", "west"};
            if (java == "minecraft:repeater" && count == 64) { // delay, facing, locked, powered
                name = off % 2 == 0 ? "minecraft:powered_repeater" : "minecraft:unpowered_repeater";
                props = {{"repeater_delay", std::to_string(off / 16)},
                         {"cardinal_direction", kOpposite[(off / 4) % 4]},
                         {"locked", (off / 2) % 2 == 0 ? "1" : "0"}};
                return true;
            }
            if (java == "minecraft:comparator" && count == 16) { // facing, mode, powered
                const bool powered = off % 2 == 0;
                name = powered ? "minecraft:powered_comparator" : "minecraft:unpowered_comparator";
                props = {{"cardinal_direction", kOpposite[off / 4]},
                         {"output_subtract_bit", (off / 2) % 2 == 1 ? "1" : "0"},
                         {"output_lit_bit", powered ? "1" : "0"}};
                return true;
            }
            static constexpr const char* kDirection[] = {"north", "east", "south", "west", "up", "down"};
            if ((java == "minecraft:lantern" || java == "minecraft:soul_lantern") &&
                count == 4) { // hanging, wl
                props = {{"hanging", off / 2 == 0 ? "1" : "0"}};
                return true;
            }
            if ((java == "minecraft:campfire" || java == "minecraft:soul_campfire") && count == 32) {
                // facing, lit, signal_fire, waterlogged
                props = {{"cardinal_direction", kHorizontal[off / 8]},
                         {"extinguished", (off / 4) % 2 == 0 ? "0" : "1"}};
                return true;
            }
            if (EndsWith(java, "candle") && count == 16) { // candles 1-4, lit, waterlogged
                props = {{"candles", std::to_string(off / 4)}, {"lit", (off / 2) % 2 == 0 ? "1" : "0"}};
                return true;
            }
            if (java == "minecraft:sea_pickle" && count == 8) { // pickles 1-4, waterlogged
                props = {{"cluster_count", std::to_string(off / 2)}, {"dead_bit", off % 2 == 0 ? "0" : "1"}};
                return true;
            }
            if ((java == "minecraft:amethyst_cluster" || EndsWith(java, "_amethyst_bud")) && count == 12) {
                props = {{"block_face", kDirection[off / 2]}}; // facing (6), waterlogged
                return true;
            }
            // Java horizontal order north, south, west, east -> legacy/Bedrock "direction"
            // (south 0, west 1, north 2, east 3).
            static constexpr int kDir4[] = {2, 0, 1, 3};
            const auto bit = [](bool on) {
                return std::string(on ? "1" : "0");
            };
            if ((java == "minecraft:furnace" || java == "minecraft:smoker" ||
                 java == "minecraft:blast_furnace") &&
                count == 8) { // facing, lit
                if (off % 2 == 0)
                    name = java == "minecraft:furnace"  ? "minecraft:lit_furnace"
                           : java == "minecraft:smoker" ? "minecraft:lit_smoker"
                                                        : "minecraft:lit_blast_furnace";
                props = {{"cardinal_direction", kHorizontal[off / 2]}};
                return true;
            }
            if ((java == "minecraft:chest" || java == "minecraft:trapped_chest") &&
                count == 24) { // facing, type, wl
                props = {{"cardinal_direction", kHorizontal[off / 6]}};
                return true;
            }
            if (java == "minecraft:ender_chest" && count == 8) {
                props = {{"cardinal_direction", kHorizontal[off / 2]}};
                return true;
            }
            if (java == "minecraft:hopper" && count == 10) { // enabled, facing (down,north,south,west,east)
                static constexpr int kHopper[] = {0, 2, 3, 4, 5};
                props = {{"facing_direction", std::to_string(kHopper[off % 5])},
                         {"toggle_bit", bit(off / 5 != 0)}};
                return true;
            }
            if (java == "minecraft:ladder" && count == 8) { // facing, waterlogged
                props = {{"facing_direction", std::to_string(kFacing[off / 2])}};
                return true;
            }
            if (java == "minecraft:lever" && count == 24) { // face, facing, powered
                const uint32_t face = off / 8, facing = (off / 2) % 4;
                const bool zAxis = facing < 2;
                const char* direction = face == 1   ? kHorizontal[facing]
                                        : face == 0 ? (zAxis ? "up_north_south" : "up_east_west")
                                                    : (zAxis ? "down_north_south" : "down_east_west");
                props = {{"lever_direction", direction}, {"open_bit", bit(off % 2 == 0)}};
                return true;
            }
            if (java == "minecraft:tripwire_hook" && count == 16) { // attached, facing, powered
                props = {{"direction", std::to_string(kDir4[(off / 2) % 4])},
                         {"attached_bit", bit(off / 8 == 0)},
                         {"powered_bit", bit(off % 2 == 0)}};
                return true;
            }
            if (java == "minecraft:cocoa" && count == 12) { // age, facing
                props = {{"age", std::to_string(off / 4)}, {"direction", std::to_string(kDir4[off % 4])}};
                return true;
            }
            if (java == "minecraft:lectern" && count == 16) { // facing, has_book, powered
                props = {{"cardinal_direction", kHorizontal[off / 4]}, {"powered_bit", bit(off % 2 == 0)}};
                return true;
            }
            if ((java == "minecraft:beehive" || java == "minecraft:bee_nest") &&
                count == 24) { // facing, honey
                props = {{"direction", std::to_string(kDir4[off / 6])},
                         {"honey_level", std::to_string(off % 6)}};
                return true;
            }
            if (java == "minecraft:loom" && count == 4) {
                props = {{"direction", std::to_string(kDir4[off])}};
                return true;
            }
            if (java == "minecraft:composter" && count == 9) {
                props = {{"composter_fill_level", std::to_string(off)}};
                return true;
            }
            if (java == "minecraft:respawn_anchor" && count == 5) {
                props = {{"respawn_anchor_charge", std::to_string(off)}};
                return true;
            }
            if (java == "minecraft:grindstone" && count == 12) { // face, facing
                static constexpr const char* kAttach[] = {"standing", "side", "hanging"};
                props = {{"attachment", kAttach[off / 4]}, {"direction", std::to_string(kDir4[off % 4])}};
                return true;
            }
            if (java == "minecraft:bell" && count == 32) { // attachment, facing, powered
                static constexpr const char* kAttach[] = {"standing", "hanging", "side", "multiple"};
                props = {{"attachment", kAttach[off / 8]},
                         {"direction", std::to_string(kDir4[(off / 2) % 4])},
                         {"toggle_bit", bit(off % 2 == 0)}};
                return true;
            }
            if (java == "minecraft:pointed_dripstone" && count == 20) { // thickness, vertical_direction, wl
                static constexpr const char* kThickness[] = {"merge", "tip", "frustum", "middle", "base"};
                props = {{"dripstone_thickness", kThickness[off / 4]}, {"hanging", bit((off / 2) % 2 == 1)}};
                return true;
            }
            if (java == "minecraft:turtle_egg" && count == 12) { // eggs 1-4, hatch 0-2
                static constexpr const char* kEggs[] = {"one_egg", "two_egg", "three_egg", "four_egg"};
                static constexpr const char* kCrack[] = {"no_cracks", "cracked", "max_cracked"};
                props = {{"turtle_egg_count", kEggs[off / 3]}, {"cracked_state", kCrack[off % 3]}};
                return true;
            }
            if (java == "minecraft:bamboo" && count == 12) { // age, leaves, stage
                static constexpr const char* kLeaves[] = {"no_leaves", "small_leaves", "large_leaves"};
                props = {{"bamboo_stalk_thickness", off / 6 == 0 ? "thin" : "thick"},
                         {"bamboo_leaf_size", kLeaves[(off / 2) % 3]},
                         {"age_bit", bit(off % 2 == 1)}};
                return true;
            }
            if (java == "minecraft:scaffolding" && count == 32) { // bottom, distance, waterlogged
                props = {{"stability_check", bit(off / 16 == 0)},
                         {"stability", std::to_string((off / 2) % 8)}};
                return true;
            }
            if (java == "minecraft:pink_petals" && count == 16) { // facing, flower_amount 1-4
                props = {{"cardinal_direction", kHorizontal[off / 4]}, {"growth", std::to_string(off % 4)}};
                return true;
            }
            if (java == "minecraft:mangrove_propagule" && count == 40) { // age, hanging, stage, waterlogged
                props = {{"propagule_stage", std::to_string(off / 8)}, {"hanging", bit((off / 4) % 2 == 0)}};
                return true;
            }
            if (java == "minecraft:big_dripleaf" && count == 32) { // facing, tilt, waterlogged
                static constexpr const char* kTilt[] = {"none", "unstable", "partial_tilt", "full_tilt"};
                props = {{"cardinal_direction", kHorizontal[off / 8]},
                         {"big_dripleaf_tilt", kTilt[(off / 2) % 4]},
                         {"big_dripleaf_head", "1"}};
                return true;
            }
            if (java == "minecraft:big_dripleaf_stem" && count == 8) { // facing, waterlogged
                props = {{"cardinal_direction", kHorizontal[off / 2]}, {"big_dripleaf_head", "0"}};
                return true;
            }
            if (java == "minecraft:small_dripleaf" && count == 16) { // facing, half, waterlogged
                props = {{"cardinal_direction", kHorizontal[off / 4]},
                         {"upper_block_bit", bit((off / 2) % 2 == 0)}};
                return true;
            }
            // Block-entity blocks: Bedrock uses one block per kind and keeps colour or pattern
            // in the block entity. Without these they resolved to stone.
            if (EndsWith(java, "_bed") && count == 16) { // facing, occupied, part (head, foot)
                name = "minecraft:bed";
                props = {{"direction", std::to_string(kDir4[off / 4])},
                         {"occupied_bit", bit((off / 2) % 2 == 0)},
                         {"head_piece_bit", bit(off % 2 == 0)}};
                return true;
            }
            if (java.starts_with("minecraft:potted_") && count == 1) {
                name = "minecraft:flower_pot";
                props.clear();
                return true;
            }
            if ((EndsWith(java, "_wall_skull") || EndsWith(java, "_wall_head")) && count == 4) { // facing
                const size_t cut = java.rfind("_wall_");
                name = std::string(java.substr(0, cut)) + (EndsWith(java, "_skull") ? "_skull" : "_head");
                props = {{"facing_direction", std::to_string(kFacing[off])}};
                return true;
            }
            if (EndsWith(java, "_wall_banner") && count == 4) { // facing
                name = "minecraft:wall_banner";
                props = {{"facing_direction", std::to_string(kFacing[off])}};
                return true;
            }
            if (EndsWith(java, "_banner") && count == 16) { // rotation
                name = "minecraft:standing_banner";
                props = {{"ground_sign_direction", std::to_string(off)}};
                return true;
            }
            if (EndsWith(java, "_wall_sign") && count == 8) { // facing, waterlogged
                props = {{"facing_direction", std::to_string(kFacing[off / 2])}};
                return true;
            }
            if (EndsWith(java, "_sign") && !EndsWith(java, "_hanging_sign") &&
                count == 32) {    // rotation, waterlogged
                if (name == java) // spruce_sign -> spruce_standing_sign
                    name = std::string(java.substr(0, java.size() - 5)) + "_standing_sign";
                props = {{"ground_sign_direction", std::to_string(off / 2)}};
                return true;
            }
            return false;
        }

        using LightCells = std::array<uint8_t, 4096>;

        // Replaces one of the two light values of every cell. No data means darkness.
        void SetNibbles(LightCells& cells, std::span<const uint8_t> nibbles, int shift) {
            const uint8_t kept = 0xf0 >> shift;
            for (size_t i = 0; i < cells.size() / 2; ++i) {
                const uint8_t pair = nibbles.empty() ? 0 : nibbles[i];
                cells[i * 2] = (cells[i * 2] & kept) | ((pair & 15) << shift);
                cells[i * 2 + 1] = (cells[i * 2 + 1] & kept) | ((pair >> 4) << shift);
            }
        }
    }

    std::pair<uint16_t, uint16_t> java::WorldActions::ResolveBlock1201(uint32_t state) {
        auto& known = game.javaPlay.modernBlocks;
        if (state < known.size() && known[state])
            return *known[state];

        const auto block = FindBlock1201(state);
        if (state < java::v763::BlockStates()) {
            known.resize(java::v763::BlockStates());
            known[state] = block;
        }
        return block;
    }

    std::pair<uint16_t, uint16_t> java::WorldActions::FindBlock1201(uint32_t state) {
        static const auto legacy = LegacyStates();
        std::string name(java::v763::BlockName(state));
        auto it = legacy.find(name);
        const uint16_t base = it == legacy.end() ? 16 : it->second;
        const auto raw = java::v763::CollisionState(state, base);
        uint16_t local = 0;

        // Families whose appearance depends on properties the collision variants do not
        // keep (log axis, wall arms, button and torch facing, sign rotation) and blocks
        // whose Java name differs from Bedrock's: resolve them from the decoded state.
        {
            const auto slot = java::v763::StateOffset(state);
            if (name.ends_with("shulker_box") && slot.count == std::size(kFacing6)) {
                const auto box =
                    game.Palette().ShulkerBox(std::string(BedrockName(name)), kFacing6[slot.offset]);
                return {box, raw};
            }
            std::string bedrock;
            Props props;
            if (raw && slot.count && DecodeAppearance(name, slot.offset, slot.count, bedrock, props)) {
                if (const auto id = game.Palette().Registry().FindMatching(bedrock, props))
                    return {id, raw};
            }
            if (raw && it == legacy.end() && name != "minecraft:snow") {
                const std::string_view renamed = BedrockName(name);
                if (renamed != name)
                    if (const auto id = game.Palette().Registry().FindMatching(std::string(renamed),
                                                                               java::LegacyProperties(raw)))
                        return {id, raw};
            }
        }

        if (raw && (it != legacy.end() || name == "minecraft:snow")) {
            local = ResolveBlock(raw);
        } else if (raw) {
            const auto id = game.Palette().Registry().FindMatching(name, java::LegacyProperties(raw));
            local = id ? id : ResolveBlock(raw);
        }

        return {local, raw};
    }

    java::v763::Dimension java::WorldActions::Dimension1201() const {
        return game.javaPlay.dimension;
    }

    float java::WorldActions::MiningProgress(uint16_t state,
                                             const physics::java189::MiningConditions& input) const {
        return java::v763::MiningProgress(state, game.javaPlay.state1201.tags, input);
    }

    void java::WorldActions::SetBiomeName(uint8_t id, const std::string& name) {
        game.javaPlay.localBiomes.try_emplace(name, id);
    }

    bool java::PlayPackets::ReadWorld1201(java::Reader& in, bool respawn) {
        uint32_t eid = 0;
        uint8_t mode = 0;
        if (!respawn) {
            eid = in.U32();
            bool hard = in.U8() != 0;
            mode = in.U8() | (hard ? 8 : 0);
            in.U8();
            auto levels = in.Var();
            if (levels > 4096)
                return false;
            for (uint32_t i = 0; i < levels; i++)
                in.String();

            game.javaPlay.dimensions.clear();
            game.javaPlay.chatTypes.clear();
            java::v763::Biomes biomes;
            java::v763::TrimRegistry trims;
            if (!java::v763::Registry(in, game.javaPlay.dimensions, biomes, game.javaPlay.chatTypes,
                                      &trims)) {
                LogWarn("java", "the registries of the server are damaged");
                return false;
            }
            if (game.javaPlay.dimensions.empty() || biomes.empty() || game.javaPlay.chatTypes.empty())
                LogWarn("java", "incomplete registries: {} dimensions, {} biomes, {} chat types",
                        game.javaPlay.dimensions.size(), biomes.size(), game.javaPlay.chatTypes.size());

            game.javaPlay.trims = std::move(trims);

            game.javaPlay.biomeIds.clear();
            for (const auto& [id, name] : biomes) {
                if (game.javaPlay.biomeIds.size() <= id)
                    game.javaPlay.biomeIds.resize(size_t(id) + 1, kDefaultBiome);

                auto local = game.javaPlay.localBiomes.find(name);
                if (local != game.javaPlay.localBiomes.end())
                    game.javaPlay.biomeIds[id] = local->second;
            }
        }
        const auto type = java::v763::ReadName(in);
        auto key = java::v763::ReadName(in);
        auto entry = game.javaPlay.dimensions.find(type);
        const bool known = entry != game.javaPlay.dimensions.end();
        if (!known)
            LogWarn("java", "the server did not describe the dimension {}", type);
        auto dim = known ? entry->second : java::v763::VanillaDimension(type);
        if (dim.bottom < -4 || dim.sections < 1 || dim.bottom + dim.sections > 20) {
            LogWarn("java", "the dimension {} goes from {} to {}, which Perlin cannot show", type,
                    dim.Bottom(), dim.Top());
            return false;
        }
        in.U64();
        bool respawnScreen = true;
        if (respawn) {
            mode = in.U8();
            in.U8();
        } else {
            in.Var();
            game.Loading().grantedRadius = std::min(in.Var(), 32u);
            game.javaPlay.state1201.simulationDistance = in.Var();
            in.U8();
            respawnScreen = in.U8() != 0;
        }
        in.U8();
        bool flat = in.U8() != 0;
        if (respawn)
            in.U8();
        if (in.U8()) {
            in.String();
            in.U64();
        }
        in.Var();
        if (!in.ok || in.Remaining()) {
            LogWarn("java", "the description of the world {} ({}) does not end where it should", key, type);
            return false;
        }

        const int wire = type == "minecraft:the_nether" ? -1 : type == "minecraft:the_end" ? 1 : 0;
        if (respawn) {
            int difficulty;
            difficulty = game.World().settings.difficulty;

            const bool changed = game.javaPlay.worldKey != key || game.javaPlay.wireDimension != wire;
            if (!RespawnWorld(mode, wire, difficulty, flat, changed))
                return false;
        } else {
            if (!JoinWorld(eid, mode, wire, 0, flat))
                return false;
            game.World().settings.rules["doimmediaterespawn"] = respawnScreen ? 0 : 1;
        }

        game.javaPlay.predictions = {};
        game.javaPlay.collisionPose = {};
        game.javaPlay.worldKey = std::move(key);
        game.javaPlay.dimension = dim;

        game.javaPlay.skyLight = dim.sky;
        return respawn || AnnounceChat();
    }

    bool java::PlayPackets::AnnounceChat() {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        java::Writer session;
        if (!game.javaPlay.chatSigner.Announce(game.Connection().playerUuid, millis, session))
            return true;

        return game.javaPlay.Transport()->Send(0x06, session.bytes);
    }

    std::array<uint8_t, 4096>
    java::PlayPackets::ExpandBiomes1201(const std::array<uint16_t, 64>& samples) const {
        std::array<uint8_t, 4096> biomes;
        for (size_t j = 0; j < biomes.size(); ++j) {
            const auto bx = (j >> 8) / 4;
            const auto bz = ((j >> 4) & 15) / 4;
            const auto by = (j & 15) / 4;
            const auto id = samples[by * 16 + bz * 4 + bx];
            biomes[j] = id < game.javaPlay.biomeIds.size() ? game.javaPlay.biomeIds[id] : kDefaultBiome;
        }

        return biomes;
    }

    void java::PlayPackets::ApplyBiomes(int x, int z, int y, const std::array<uint16_t, 64>& samples) {
        const auto biomes = ExpandBiomes1201(samples);
        game.NetLevel().SetBiomeSubChunk(x, z, y, biomes.data());
    }

    bool java::PlayPackets::DecodeWorldEvent(uint32_t id, java::Reader& in) {
        namespace modern = java::v763;

        switch (id) {
        case 0x09: {
            const auto packed = in.U64();
            const auto action = in.U8();
            const auto value = in.U8();
            const auto block = modern::BlockType(in.Var());
            if (!in.ok || block.empty())
                return false;

            const int x = modern::Signed(packed >> 38, 26);
            const int y = modern::Signed(packed, 12);
            const int z = modern::Signed(packed >> 12, 26);
            if (block == "minecraft:piston" || block == "minecraft:sticky_piston") {
                const auto dimension = game.javaWorld.Dimension1201();
                physics::java1201::PistonWorld world;
                world.bottom = dimension.bottom * 16;
                world.top = world.bottom + dimension.sections * 16;
                world.border = game.javaWorld.Border();
                world.state = [&](physics::java1201::PistonCell position) -> uint16_t {
                    const auto [bx, by, bz] = position;
                    const auto states = game.NetLevel().JavaStatesSnapshot(bx >> 4, bz >> 4);
                    return states ? states->WireState(bx, by, bz) : UINT16_MAX;
                };

                world.motion = [&](physics::java1201::PistonCell position)
                    -> std::optional<physics::java1201::MovingBlock> {
                    const auto [bx, by, bz] = position;
                    const auto states = game.NetLevel().JavaStatesSnapshot(bx >> 4, bz >> 4);
                    const auto* piston = states ? states->PistonAt(bx, by, bz) : nullptr;
                    if (piston)
                        return piston->block;

                    return std::nullopt;
                };

                const bool sticky = block == "minecraft:sticky_piston";
                const auto changes =
                    physics::java1201::PlanPiston(world, {x, y, z}, sticky, action, value & 7);
                for (const auto& change : changes) {
                    const auto [bx, by, bz] = change.position;
                    if (change.motion) {
                        const auto [local, raw] = game.javaWorld.ResolveBlock1201(change.motion->state);
                        const JavaPiston piston{*change.motion, local, raw};
                        game.NetLevel().SetJavaBlock(bx, by, bz, local, raw, change.wire, &piston);
                    } else {
                        const auto [local, raw] = game.javaWorld.ResolveBlock1201(change.wire);
                        game.NetLevel().SetJavaBlock(bx, by, bz, local, raw, change.wire);
                    }
                }

                return true;
            }

            if (block == "minecraft:note_block") {
                java::Writer event;
                event.Position(x, y, z);
                event.U8(action);
                event.U8(value);
                event.Var(25);
                java::Reader body{event.bytes};
                return Decode(0x24, body);
            }

            if (action == 1 && (block == "minecraft:chest" || block == "minecraft:trapped_chest" ||
                                block == "minecraft:ender_chest" || block.ends_with("shulker_box")))
                game.BlockEntities().SetLidOpen(x, y, z, value != 0);

            return true;
        }

        case 0x0d:
            return ReadBiomes1201(in);

        case 0x18: {
            const auto victim = in.Var();
            in.Var();
            const auto cause = in.Var();
            const auto direct = in.Var();
            std::optional<glm::dvec3> origin;
            if (in.U8())
                origin = glm::dvec3{in.F64(), in.F64(), in.F64()};

            if (!in.ok)
                return false;

            if (victim == game.Movement().runtimeId) {
                entity::Entity attacker;
                const auto source = direct ? direct : cause;
                if (!origin && source && game.Entities().Find(source - 1, attacker))
                    origin = attacker.pos;

                // The separate hurt animation packet triggers the camera shake.
                if (origin && std::isfinite(origin->x) && std::isfinite(origin->z))
                    game.Player().NoteKnockback(game.javaPlay.position[0] - origin->x,
                                                game.javaPlay.position[2] - origin->z);
            } else {
                if (const auto source = cause ? cause : direct)
                    mods::ActorWatch::Get().NameAttacker(source - 1);
                game.Entities().Hurt(victim);
            }

            return true;
        }

        case 0x26: {
            java::ParticleBurst burst;
            uint32_t state = 0;
            if (!modern::ReadParticle(in, burst, state))
                return false;

            if (burst.Finite() && burst.SpawnCount()) {
                perlin::session::ParticleEvent event;
                if (burst.IsBlock())
                    event.data = game.javaWorld.ResolveBlock1201(state).first;

                event.javaBurst = burst;
                game.Events().PushParticle(std::move(event));
            }

            return true;
        }

        case 0x2e: {
            const auto body = in.data.subspan(in.at);
            const glm::dvec3 position{in.F64(), in.F64(), in.F64()};
            const float yaw = in.F32();
            const float pitch = in.F32();
            if (!in.ok || in.Remaining() ||
                !java::ValidPositionLook({{position.x, position.y, position.z}, yaw, pitch}))
                return false;

            const auto vehicle = game.Movement().ridingUid;
            if (!vehicle || !game.Movement().ridingDriver)
                return true;

            game.Entities().CorrectJavaVehicle(vehicle, position, yaw, pitch);
            return game.javaPlay.Transport()->Send(0x18, body);
        }

        case 0x3b: {
            const auto anchor = in.Var();
            glm::dvec3 target{in.F64(), in.F64(), in.F64()};
            if (in.U8()) {
                const auto eid = in.Var();
                const auto eyes = in.Var();
                if (eyes > 1)
                    return false;

                entity::Entity entity;
                if (game.Entities().Find(eid, entity)) {
                    target = entity.pos;
                    if (eyes)
                        target.y += entity.isPlayer ? 1.62 : std::max(0.f, entity.boxHeight) * 0.85;
                }
            }

            if (!in.ok || anchor > 1 || !java::ValidPositionLook({{target.x, target.y, target.z}}))
                return false;

            const double dx = target.x - game.javaPlay.position[0];
            const double dy = target.y - game.javaPlay.position[1] - (anchor ? game.javaPlay.eyeHeight : 0.f);
            const double dz = target.z - game.javaPlay.position[2];

            perlin::session::ServerMotion motion;
            motion.hasRotation = true;
            motion.yaw = glm::degrees(std::atan2(-dx, dz));
            motion.pitch = -glm::degrees(std::atan2(dy, std::hypot(dx, dz)));
            game.Movement().QueueServerMotion(motion);
            return true;
        }

        case 0x4e:
            game.javaPlay.state1201.centerX = int32_t(in.Var());
            game.javaPlay.state1201.centerZ = int32_t(in.Var());
            return in.ok;

        case 0x53: {
            const auto eid = in.U32();
            const auto holder = in.U32();
            entity::Entity mob;
            if (in.ok && game.Entities().Find(eid, mob)) {
                const auto leash = entity::flag::Leashed;
                game.Entities().SetFlags(eid, holder ? mob.flags | leash : mob.flags & ~leash);
            }

            return in.ok;
        }

        case 0x5c:
            game.javaPlay.state1201.simulationDistance = in.Var();
            return in.ok;

        case 0x63: {
            const auto flags = in.U8();
            perlin::session::SoundRequest sound;
            sound.kind = perlin::session::SoundRequest::Kind::Stop;
            if (flags & 1)
                sound.javaSource = in.Var();

            if (flags & 2) {
                sound.name = in.String();
                if (sound.name.starts_with("minecraft:"))
                    sound.name.erase(0, 10);
            }

            if (!in.ok || flags > 3 || ((flags & 2) && sound.name.empty()))
                return false;

            sound.stopAll = flags == 0;
            game.Events().PushSound(std::move(sound));
            return true;
        }

        case 0x66: {
            // No debug query is outstanding. Unsolicited replies cannot update the world.
            in.Var();
            json::Value response;
            return java::ReadJavaNbt(in, response);
        }

        default:
            return false;
        }
    }

    bool java::PlayPackets::ReadBiomes1201(java::Reader& in) {
        const auto count = in.Var();
        if (!game.javaPlay.joined || count > in.Remaining() / 9)
            return false;

        std::vector<std::array<uint16_t, 64>> sections;
        for (uint32_t column = 0; column < count; ++column) {
            const auto packed = in.U64();
            const auto x = int32_t(packed);
            const auto z = int32_t(packed >> 32);
            if (!java_session_detail::SaneColumn(x, z) ||
                !java::v763::BiomeSections(in, game.javaPlay.dimension.sections, sections))
                return false;

            for (int i = 0; i < game.javaPlay.dimension.sections; ++i)
                ApplyBiomes(x, z, game.javaPlay.dimension.bottom + i, sections[i]);
        }

        return in.ok;
    }

    bool java::PlayPackets::ReadColumn1201(java::Reader& in, bool full) {
        int x = int32_t(full ? in.U32() : in.Var());
        int z = int32_t(full ? in.U32() : in.Var());
        if (!game.javaPlay.joined || !java_session_detail::SaneColumn(x, z))
            return false;

        std::vector<java::v763::Section> sections;
        std::vector<java::v763::BlockEntityUpdate> updates;
        if (full && !java::v763::Sections(in, game.javaPlay.dimension.sections, sections, updates))
            return false;
        java::v763::Light update;
        if (!update.Read(in, game.javaPlay.dimension.sections))
            return false;

        std::vector<Level::JavaColumnSection> prepared;
        JavaChunkStates states;
        states.bottom = Chunk::MIN_Y / 16;
        Level::ChunkWriteTarget target{};
        if (full) {
            game.javaPlay.predictions.Forget(x, z);
            game.NetLevel().EnsureChunk(x, z, true);
            target = game.NetLevel().CaptureChunkWriteTarget(x, z);
            prepared.reserve(sections.size());
            int uniform = -1;
            for (int i = 0; i < game.javaPlay.dimension.sections; i++) {
                const int y = game.javaPlay.dimension.bottom + i;
                const int index = y - states.bottom;
                const auto& cells = sections[i].cells;
                auto& section = prepared.emplace_back();
                section.y = y;
                if (i > 0 && sections[i].biomes == sections[i - 1].biomes)
                    section.biomes = prepared[i - 1].biomes;
                else
                    section.biomes = std::make_shared<const std::array<uint8_t, 4096>>(
                        ExpandBiomes1201(sections[i].biomes));

                // Most sections of a column are air and can share their cells.
                if (std::memcmp(&cells[0], &cells[1], sizeof(cells) - sizeof(cells[0])) == 0) {
                    if (uniform >= 0 && sections[uniform].cells[0] == cells[0]) {
                        const int same = index + uniform - i;
                        states.sections[index] = states.sections[same];
                        states.wireSections[index] = states.wireSections[same];
                        section.blocks.uniform = prepared[uniform].blocks.uniform;
                        continue;
                    }
                    uniform = i;
                }

                std::array<uint16_t, 4096> mapped;
                auto raw = std::make_shared<JavaChunkStates::Section>();
                auto last = cells[0];
                auto block = game.javaWorld.ResolveBlock1201(last);
                for (int j = 0; j < 4096; j++) {
                    if (cells[j] != last) {
                        last = cells[j];
                        block = game.javaWorld.ResolveBlock1201(last);
                    }
                    mapped[j] = block.first;
                    (*raw)[j] = block.second;
                }

                states.sections[index] = std::move(raw);
                states.wireSections[index] = std::make_shared<JavaChunkStates::Section>(cells);
                section.blocks = SectionBlocks::FromCells(mapped.data());
            }
        }
        auto light = full ? JavaChunkLight{} : game.NetLevel().JavaLightSnapshot(x, z);
        light.bottom = Chunk::MIN_Y / 16;
        light.authoritative = true;
        light.sky = game.javaPlay.dimension.sky;

        // The light masks include one extra section below and above the dimension.
        const auto skyChanges = update.mask[0] | update.mask[2];
        const auto blockChanges = update.mask[1] | update.mask[3];

        std::shared_ptr<const LightCells> dark;
        for (int section = 0; section < game.javaPlay.dimension.sections; ++section) {
            const int maskIndex = section + 1;
            const auto bit = 1ull << maskIndex;
            if (((skyChanges | blockChanges) & bit) == 0)
                continue;

            const int sectionY = game.javaPlay.dimension.bottom + section;
            auto& current = light.sections[sectionY - light.bottom];
            const auto sky = update.data[0][maskIndex];
            const auto block = update.data[1][maskIndex];
            if (!current && sky.empty() && block.empty()) {
                if (!dark)
                    dark = std::make_shared<const LightCells>();
                current = dark;
                continue;
            }

            auto cells = current ? std::make_shared<LightCells>(*current) : std::make_shared<LightCells>();
            if (skyChanges & bit)
                SetNibbles(*cells, sky, 4);
            if (blockChanges & bit)
                SetNibbles(*cells, block, 0);

            current = std::move(cells);
        }

        if (full) {
            if (!game.NetLevel().SetJavaColumn(x, z, prepared, std::move(states), std::move(light), 0, true,
                                               target))
                return false;
            game.BlockEntities().RemoveChunk(x, z);
            for (const auto& entityUpdate : updates)
                game.BlockEntities().Set(x * 16 + entityUpdate.x, entityUpdate.y, z * 16 + entityUpdate.z,
                                         entityUpdate.data);
            game.NetLevel().MarkComplete(x, z);
            ++game.Loading().chunksReceived;
        } else {
            game.NetLevel().SetJavaLighting(x, z, std::move(light), true);
        }
        return true;
    }
}
