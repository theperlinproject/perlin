#include "world/level/block/PlacementState.hpp"

#include "util/NameTable.hpp"
#include "util/Strings.hpp"
#include "world/level/block/BlockDefinition.hpp"
#include "world/level/block/Blocks.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <string>
#include <utility>

namespace perlin {
    namespace {
        constexpr int kDown = 0, kUp = 1, kNorth = 2, kSouth = 3, kWest = 4, kEast = 5;
        constexpr std::string_view kFaceName[6] = {"down", "up", "north", "south", "west", "east"};

        int Opposite(int face) {
            return face ^ 1;
        }

        // Bedrock turns a dispenser up or down by where the player is, not by where they look: next to
        // the cell and above its floor, or below it with the whole body.
        int Looking3d(const PlacementAim& aim) {
            constexpr double kBeside = 1.5, kBodyHeight = 1.8;
            const auto [x, y, z] = aim.feet;
            if (std::abs(x) < kBeside && std::abs(z) < kBeside) {
                if (y > 0)
                    return kDown;
                if (y + kBodyHeight < 0)
                    return kUp;
            }
            return Looking(aim.yaw);
        }

        int Clockwise(int face) {
            switch (face) {
            case kNorth:
                return kEast;
            case kEast:
                return kSouth;
            case kSouth:
                return kWest;
            default:
                return kNorth;
            }
        }

        // Which of the two ways across the clicked wall the player looks: a hanging sign turns its side
        // to the wall and its front to the player.
        int LookingAlong(int wall, float yaw) {
            const double turn = yaw * std::numbers::pi / 180.0;
            if (wall == kNorth || wall == kSouth)
                return std::sin(turn) > 0 ? kWest : kEast;
            return std::cos(turn) > 0 ? kSouth : kNorth;
        }

        // The old horizontal numbering: south 0, west 1, north 2, east 3.
        int32_t Legacy(int face) {
            switch (face) {
            case kSouth:
                return 0;
            case kWest:
                return 1;
            case kNorth:
                return 2;
            default:
                return 3;
            }
        }

        // Stairs: east 0, west 1, south 2, north 3.
        int32_t Weirdo(int face) {
            switch (face) {
            case kEast:
                return 0;
            case kWest:
                return 1;
            case kSouth:
                return 2;
            default:
                return 3;
            }
        }

        // The sixteenth of a turn to which a sign on the ground is turned.
        int32_t SignDirection(float yaw) {
            return static_cast<int>(std::floor((yaw + 180.0f) * 16.0f / 360.0f + 0.5f)) & 15;
        }

        bool Has(const StateList& states, const std::string& key) {
            for (const auto& [k, v] : states)
                if (k == key)
                    return true;
            return false;
        }

        void Put(StateList& states, const std::string& key, StateValue value) {
            for (auto& [k, v] : states)
                if (k == key)
                    v = std::move(value);
        }

        // A state of the game, or the block's default when the combination does not exist.
        uint16_t Valid(BlockRegistry& registry, const std::string& name, StateList states,
                       uint16_t fallback) {
            const uint16_t id = registry.Intern(name, std::move(states));
            const bool olderVersion = !registry.Current(fallback);
            return olderVersion || registry.Current(id) ? id : fallback;
        }

        uint16_t WithNumber(BlockRegistry& registry, uint16_t block, std::string_view key, int number) {
            StateList states = registry.States(block);
            for (auto& [name, value] : states)
                if (name == key)
                    value = NumberLike(value, number);
            return registry.Intern(registry.Name(block), std::move(states));
        }

        // The bit of a lichen on the block behind each clicked face.
        constexpr int32_t kGrownOver[6] = {2, 1, 4, 16, 32, 8};

        constexpr std::array<BlockCell, 6> kStep{
            {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}}};

        BlockCell Beside(const BlockCell& cell, int face) {
            const auto& step = kStep[static_cast<size_t>(face)];
            return {cell[0] + step[0], cell[1] + step[1], cell[2] + step[2]};
        }

        std::string_view Bare(const BlockRegistry& registry, uint16_t block) {
            return str::StripNamespace(registry.Name(block));
        }

        // What a block asks of the one that holds it.
        enum class Hold : uint8_t {
            Never,
            Anything,
            Middle,
            MiddleOrRim,
            Chains,
            Rim,
            Sill,
            Whole,
            Ground,
            WholeOrLeaves,
            Snow,
            Cube,
            Opaque,
            Soil,
            DrySoil,
            WetSoil,
            DripleafSoil,
            MushroomSoil,
            NetherSoil,
            RoseSoil,
            BambooSoil,
            Clay,
            Farmland,
            SoulSand,
            Sand,
            Shore,
            EndStone,
            Chorus,
            JungleLog,
            Water,
        };

        // Where a block goes when the clicked face does not hold it.
        enum class Elsewhere : uint8_t { FloorFirst, WallsFirst, CeilingFirst, Walls, Nowhere };

        // Where a block may be fastened. One that is not listed stands anywhere.
        struct Footing {
            Hold floor = Hold::Never, wall = Hold::Never, ceiling = Hold::Never;
            Elsewhere elsewhere = Elsewhere::FloorFirst;
            bool free = false;
        };
        constexpr Footing kPlant{.floor = Hold::Soil}, kCrop{.floor = Hold::Farmland},
            kNether{.floor = Hold::NetherSoil}, kMushroom{.floor = Hold::MushroomSoil},
            kDry{.floor = Hold::DrySoil}, kWet{.floor = Hold::WetSoil}, kGround{.floor = Hold::Whole},
            kRests{.floor = Hold::Anything}, kOnWater{.floor = Hold::Water},
            kTorch{.floor = Hold::Middle, .wall = Hold::Whole, .elsewhere = Elsewhere::WallsFirst},
            kAround{.floor = Hold::Whole,
                    .wall = Hold::Whole,
                    .ceiling = Hold::Whole,
                    .elsewhere = Elsewhere::Nowhere},
            kCreeper{.floor = Hold::WholeOrLeaves,
                     .wall = Hold::WholeOrLeaves,
                     .ceiling = Hold::WholeOrLeaves,
                     .elsewhere = Elsewhere::CeilingFirst},
            kHung{.floor = Hold::Anything,
                  .wall = Hold::Anything,
                  .ceiling = Hold::Anything,
                  .elsewhere = Elsewhere::Nowhere},
            kStands{.floor = Hold::Anything, .wall = Hold::Anything, .elsewhere = Elsewhere::Nowhere},
            kRepeater{.floor = Hold::MiddleOrRim}, kFree{.free = true};

        constexpr auto kFootings = std::to_array<NameRow<Footing>>({
            {"allium", kPlant},
            {"amethyst_cluster", kAround},
            {"azalea", kWet},
            {"azure_bluet", kPlant},
            {"bamboo", {.floor = Hold::BambooSoil}},
            {"bed", kRests},
            {"beetroot", kCrop},
            {"bell",
             {.floor = Hold::Whole,
              .wall = Hold::Whole,
              .ceiling = Hold::Middle,
              .elsewhere = Elsewhere::Nowhere}},
            {"big_dripleaf", {.floor = Hold::DripleafSoil}},
            {"blue_orchid", kPlant},
            {"brown_mushroom", kMushroom},
            {"bush", kPlant},
            {"cactus", {.floor = Hold::Sand}},
            {"cactus_flower", {.floor = Hold::Ground}},
            {"cake", kRests},
            {"candle", {.floor = Hold::Middle}},
            {"carrots", kCrop},
            {"cave_vines", {.ceiling = Hold::Whole}},
            {"chorus_flower",
             {.floor = Hold::EndStone, .wall = Hold::Chorus, .elsewhere = Elsewhere::Nowhere}},
            {"chorus_plant", {.floor = Hold::EndStone}},
            {"closed_eyeblossom", kPlant},
            {"cocoa", {.wall = Hold::JungleLog, .elsewhere = Elsewhere::Nowhere}},
            {"conduit", kGround},
            {"cornflower", kPlant},
            {"crimson_fungus", kNether},
            {"crimson_roots", kNether},
            {"dandelion", kPlant},
            {"deadbush", kDry},
            {"fern", kPlant},
            {"firefly_bush", kPlant},
            {"flower_pot", {.floor = Hold::Middle}},
            {"flowering_azalea", kWet},
            {"frame", kHung},
            {"frog_spawn", kOnWater},
            {"glow_frame", kHung},
            {"glow_lichen", kCreeper},
            {"golden_dandelion", kPlant},
            {"grindstone", kHung},
            {"hanging_roots", {.ceiling = Hold::Middle}},
            {"kelp", {.floor = Hold::Whole}},
            {"ladder", {.wall = Hold::Opaque, .elsewhere = Elsewhere::Walls}},
            {"lantern", {.floor = Hold::Middle, .ceiling = Hold::Middle}},
            {"large_fern", kPlant},
            {"leaf_litter", kGround},
            {"lever", kAround},
            {"lilac", kPlant},
            {"lily_of_the_valley", kPlant},
            {"mangrove_propagule", kWet},
            {"melon_stem", kCrop},
            {"nether_sprouts", kNether},
            {"nether_wart", {.floor = Hold::SoulSand}},
            {"open_eyeblossom", kPlant},
            {"oxeye_daisy", kPlant},
            {"pale_hanging_moss", {.ceiling = Hold::WholeOrLeaves}},
            {"peony", kPlant},
            {"pink_petals", kPlant},
            {"pitcher_crop", kCrop},
            {"pitcher_plant", kPlant},
            {"pointed_dripstone", {.floor = Hold::Whole, .ceiling = Hold::Whole}},
            {"poppy", kPlant},
            {"potatoes", kCrop},
            {"pumpkin_stem", kCrop},
            {"rail", kGround},
            {"red_mushroom", kMushroom},
            {"red_shrub", kPlant},
            {"redstone_wire", kGround},
            {"reeds", {.floor = Hold::Shore}},
            {"resin_clump", kCreeper},
            {"rose_bush", kPlant},
            {"scaffolding", {.floor = Hold::Rim}},
            {"sculk_vein", kCreeper},
            {"sea_lantern", kFree},
            {"sea_pickle", {.floor = Hold::Middle}},
            {"shelf_mushroom", {.wall = Hold::Whole, .elsewhere = Elsewhere::Nowhere}},
            {"short_dry_grass", kDry},
            {"short_grass", kPlant},
            {"small_dripleaf_block", {.floor = Hold::Clay}},
            {"snow_layer", {.floor = Hold::Snow}},
            {"spore_blossom", {.ceiling = Hold::Middle}},
            {"straw_bed", kRests},
            {"sulfur_spike", {.floor = Hold::Whole, .ceiling = Hold::Whole}},
            {"sunflower", kPlant},
            {"sweet_berry_bush", kPlant},
            {"tall_dry_grass", kDry},
            {"tall_grass", kPlant},
            {"torch", kTorch},
            {"torchflower", kPlant},
            {"torchflower_crop", kCrop},
            {"tripwire_hook", {.wall = Hold::Whole, .elsewhere = Elsewhere::Nowhere}},
            {"turtle_egg", {.floor = Hold::Middle}},
            {"twisting_vines", {.floor = Hold::Ground}},
            {"unpowered_comparator", kRepeater},
            {"unpowered_repeater", kRepeater},
            {"vine", {.wall = Hold::Cube, .elsewhere = Elsewhere::Nowhere}},
            {"warped_fungus", kNether},
            {"warped_roots", kNether},
            {"waterlily", kOnWater},
            {"weeping_vines", {.ceiling = Hold::Whole}},
            {"wheat", kCrop},
            {"wildflowers", kPlant},
            {"wither_rose", {.floor = Hold::RoseSoil}},
        });
        // "minecraft:polished_blackstone_button" and the like.
        constexpr auto kFootingFamilies = std::to_array<NameRow<Footing>>({
            {"amethyst_bud", kAround},
            {"banner", kStands},
            {"button", kAround},
            {"candle", {.floor = Hold::Middle}},
            {"carpet", kRests},
            {"coral", kGround},
            {"coral_block", kGround},
            {"coral_fan", {.floor = Hold::Whole, .wall = Hold::Whole, .elsewhere = Elsewhere::Nowhere}},
            {"door", {.floor = Hold::Sill, .elsewhere = Elsewhere::Nowhere}},
            {"hanging_sign", {.wall = Hold::Whole, .ceiling = Hold::Chains, .elsewhere = Elsewhere::Nowhere}},
            {"head", kStands},
            {"lantern", {.floor = Hold::Middle, .ceiling = Hold::Middle}},
            {"pressure_plate", kRepeater},
            {"rail", kGround},
            {"sapling", kPlant},
            {"sign", kStands},
            {"skull", kStands},
            {"torch", kTorch},
            {"tulip", kPlant},
        });
        static_assert(strictlySorted<Footing>(kFootings) && strictlySorted<Footing>(kFootingFamilies));

        const Footing* FootingOf(std::string_view name) {
            if (const auto* own = findByName<Footing>(kFootings, name))
                return own;
            return findByEnding<Footing>(kFootingFamilies, name);
        }

        // A part of a face, in sixteenths of its width and height.
        struct Patch {
            int u0 = 0, u1 = 16, v0 = 0, v1 = 16;
        };
        constexpr Patch kWholeFace{}, kMiddle{7, 9, 7, 9};

        bool Fills(std::span<const physics::Box> boxes, int face, const Patch& patch) {
            const int axis = face <= kUp ? 1 : face <= kSouth ? 2 : 0;
            const bool high = face == kUp || face == kSouth || face == kEast;
            const auto touches = [&](const physics::Box& box, double u, double v) {
                constexpr double kSlack = 1e-3;
                const std::array<double, 3> low{box.x0, box.y0, box.z0}, top{box.x1, box.y1, box.z1};
                const int a = axis == 0 ? 1 : 0, b = axis == 2 ? 1 : 2;
                return (high ? top[axis] >= 1 - kSlack : low[axis] <= kSlack) && low[a] <= u && u <= top[a] &&
                       low[b] <= v && v <= top[b];
            };
            for (int u = patch.u0; u < patch.u1; ++u)
                for (int v = patch.v0; v < patch.v1; ++v)
                    if (!std::ranges::any_of(boxes, [&](const physics::Box& box) {
                            return touches(box, (u + 0.5) / 16, (v + 0.5) / 16);
                        }))
                        return false;
            return true;
        }

        bool Among(std::string_view name, std::initializer_list<std::string_view> names) {
            return std::ranges::contains(names, name);
        }

        bool IsDirt(std::string_view name) {
            return Among(name, {"grass_block", "dirt", "coarse_dirt", "podzol", "mycelium", "farmland", "mud",
                                "moss_block", "pale_moss_block", "dirt_with_roots", "muddy_mangrove_roots"});
        }

        bool IsSand(std::string_view name) {
            return Among(name, {"sand", "red_sand", "suspicious_sand"});
        }

        // The level with the blocks of a placement in it.
        class Site {
        public:
            Site(BlockRegistry& registry, const PlacementLevel& level) : registry(registry), level(level) {}

            std::optional<uint16_t> At(const BlockCell& cell) const {
                const auto here = std::ranges::find(placed, cell, &PlacedBlock::cell);
                return here != placed.end() ? std::optional(here->block) : level.block(cell);
            }
            void Put(const BlockCell& cell, uint16_t block) {
                const auto here = std::ranges::find(placed, cell, &PlacedBlock::cell);
                if (here != placed.end())
                    here->block = block;
                else
                    placed.push_back({cell, block});
            }
            bool Fills(const BlockCell& cell, int face, const Patch& patch) const {
                const auto block = At(cell);
                if (!block)
                    return false;
                // These are whole blocks to what is fastened to them, whatever a player collides with.
                const std::string_view name = Bare(registry, *block);
                if (registry.StateInt(*block, "height", 0) == 7 ||
                    Among(name, {"honey_block", "mud", "soul_sand"}))
                    return true;
                if (name.ends_with("shulker_box") || (name == "cauldron" && face >= kNorth))
                    return false;
                return perlin::Fills(level.shape(*block), face, patch);
            }
            std::string_view NameAt(const BlockCell& cell) const {
                const auto block = At(cell);
                return block ? Bare(registry, *block) : std::string_view();
            }
            bool IsCube(const BlockCell& cell) const {
                for (int face = kDown; face <= kEast; ++face)
                    if (!Fills(cell, face, kWholeFace))
                        return false;
                return true;
            }
            // A cube that light does not shine through or come from.
            bool Opaque(const BlockCell& cell) const {
                const std::string_view name = NameAt(cell);
                if (Among(name, {"farmland", "grass_path"}))
                    return true;
                return !name.ends_with("glass") && !name.ends_with("leaves") && !name.ends_with("_shelf") &&
                       !Among(name, {"ice", "frosted_ice", "glowstone", "sea_lantern", "tnt", "honey_block",
                                     "beacon", "composter"}) &&
                       IsCube(cell);
            }

            // Whether the block at `cell` holds something fastened to its `face`.
            bool Holds(const BlockCell& cell, int face, Hold hold) const;

            BlockRegistry& registry;
            const PlacementLevel& level;
            std::vector<PlacedBlock> placed;
        };

        bool Site::Holds(const BlockCell& cell, int face, Hold hold) const {
            const std::string_view name = NameAt(cell);
            if (name.empty() || name == "air")
                return false;
            const bool leaves = name.ends_with("leaves");
            const auto whole = [&] {
                return !leaves && (Fills(cell, face, kWholeFace) || (name == "hopper" && face == kUp)) &&
                       (face <= kUp || !Among(name, {"honey_block", "vault"}));
            };
            const auto middle = [&] {
                return !leaves && !name.ends_with("fence_gate") && !(name == "hopper" && face == kDown) &&
                       (Fills(cell, face, kMiddle) || whole());
            };
            const bool cauldron = name == "cauldron" && face == kUp;
            const auto wetBeside = [&] {
                for (int side = kNorth; side <= kEast; ++side)
                    if (level.water(Beside(cell, side)) || NameAt(Beside(cell, side)) == "frosted_ice")
                        return true;
                return false;
            };
            switch (hold) {
            case Hold::Never:
                return false;
            case Hold::Anything:
                return name != "end_rod" && !level.shape(*At(cell)).empty();
            case Hold::Middle:
                return middle();
            case Hold::MiddleOrRim:
                return cauldron || name == "composter" || middle();
            case Hold::Chains:
                return name.ends_with("hanging_sign") || middle();
            case Hold::Rim:
                return cauldron || whole();
            case Hold::Sill:
                return cauldron || name == "grass_path" || name == "composter" || whole();
            case Hold::Whole:
                return whole();
            case Hold::Ground:
                return Among(name, {"farmland", "grass_path", "cactus"}) || whole();
            case Hold::WholeOrLeaves:
                return leaves || whole();
            case Hold::Snow:
                return leaves || (!Among(name, {"ice", "barrier"}) && whole());
            case Hold::Cube:
                return leaves || Among(name, {"farmland", "grass_path"}) ||
                       (!Among(name, {"honey_block", "composter"}) && !name.ends_with("_shelf") &&
                        IsCube(cell));
            case Hold::Opaque:
                return Opaque(cell);
            case Hold::Soil:
                return IsDirt(name);
            case Hold::DrySoil:
                return IsDirt(name) || IsSand(name) || name.ends_with("hardened_clay") ||
                       name.ends_with("terracotta");
            case Hold::WetSoil:
                return IsDirt(name) || name == "clay";
            case Hold::DripleafSoil:
                return (IsDirt(name) && name != "pale_moss_block") || name == "clay";
            case Hold::MushroomSoil:
                return name != "farmland" && whole();
            case Hold::NetherSoil:
                return IsDirt(name) || name == "soul_soil" || name.ends_with("nylium");
            case Hold::RoseSoil:
                return IsDirt(name) || Among(name, {"soul_sand", "netherrack"});
            case Hold::BambooSoil:
                return (IsDirt(name) && name != "farmland") || IsSand(name) || name == "gravel" ||
                       name.starts_with("bamboo");
            case Hold::Clay:
                return name == "clay" || name == "moss_block";
            case Hold::Farmland:
                return name == "farmland";
            case Hold::SoulSand:
                return name == "soul_sand";
            case Hold::Sand:
                return IsSand(name) || name == "cactus";
            case Hold::Shore:
                return name == "reeds" ||
                       (name != "farmland" && (IsDirt(name) || IsSand(name)) && wetBeside());
            case Hold::EndStone:
                return name == "end_stone" || name == "chorus_plant";
            case Hold::Chorus:
                return name == "chorus_plant";
            case Hold::JungleLog:
                return name == "jungle_log" || name == "jungle_wood" || name.starts_with("stripped_jungle_");
            case Hold::Water:
                return level.water(cell);
            }
            return false;
        }

        // The face on which the block is fastened, -1 when nothing holds it there.
        int Fastened(const Site& site, const Footing& footing, const BlockCell& cell, int face) {
            const auto held = [&](int side) {
                const Hold hold = side == kUp     ? footing.floor
                                  : side == kDown ? footing.ceiling
                                                  : footing.wall;
                return site.Holds(Beside(cell, Opposite(side)), side, hold);
            };
            if (held(face))
                return face;
            const auto first = [&](std::initializer_list<int> sides) {
                const auto* found = std::ranges::find_if(sides, held);
                return found != sides.end() ? *found : -1;
            };
            switch (footing.elsewhere) {
            case Elsewhere::Nowhere:
                return -1;
            case Elsewhere::Walls:
                return face >= kNorth ? first({kNorth, kSouth, kWest, kEast}) : -1;
            case Elsewhere::WallsFirst:
                return first({kNorth, kSouth, kWest, kEast, kUp});
            case Elsewhere::CeilingFirst:
                return first({kDown, kUp, kNorth, kSouth, kWest, kEast});
            case Elsewhere::FloorFirst:
                return first({kUp, kDown});
            }
            return -1;
        }

        bool IsUpperHalf(const BlockRegistry& registry, uint16_t slab) {
            return registry.StateString(slab, "minecraft:vertical_half", "bottom") == "top" ||
                   registry.StateInt(slab, "top_slot_bit", 0) != 0;
        }

        std::string DoubleSlab(const BlockRegistry& registry, const std::string& slab) {
            constexpr std::string_view kSlab = "_slab", kCutCopper = "cut_copper";
            const std::string usual = slab.substr(0, slab.size() - kSlab.size()) + "_double_slab";
            const size_t copper = slab.find(kCutCopper);
            return registry.Default(usual) || copper == std::string::npos
                       ? usual
                       : slab.substr(0, copper) + "double_" + slab.substr(copper);
        }

        // The states of `from` that `to` has as well.
        uint16_t Carry(BlockRegistry& registry, uint16_t from, uint16_t to) {
            StateList states = registry.States(to);
            for (auto& [key, value] : states)
                if (const StateValue* same = registry.State(from, key))
                    value = *same;
            return registry.Intern(registry.Name(to), std::move(states));
        }

        // The block that `there` becomes when another of its kind is put to it: a whole block of two
        // slabs, one more candle, egg or layer. `face` is the clicked one, or -1 for the cell beside it.
        std::optional<uint16_t> Joined(BlockRegistry& registry, uint16_t there, uint16_t held, int face) {
            const std::string& name = registry.Name(there);
            const std::string_view bare = str::StripNamespace(name);
            const std::string_view heldName = Bare(registry, held);
            if (bare == "cake" && heldName.ends_with("candle") &&
                registry.StateInt(there, "bite_counter", 0) == 0)
                return registry.Default(registry.Name(held) + "_cake");
            if (name != registry.Name(held))
                return std::nullopt;
            if (bare.ends_with("_slab") && !bare.contains("double")) {
                const bool upper = IsUpperHalf(registry, there);
                if (face != -1 && face != (upper ? kDown : kUp))
                    return std::nullopt;
                const auto whole = registry.Default(DoubleSlab(registry, name));
                return whole ? std::optional(Carry(registry, held, *whole)) : std::nullopt;
            }
            struct Pile {
                std::string_view state;
                int most;
            };
            static constexpr Pile kPiles[] = {
                {"height", 7}, {"candles", 3}, {"cluster_count", 3}, {"growth", 3}};
            const bool petals = Among(bare, {"pink_petals", "leaf_litter", "wildflowers"});
            for (const auto& [state, most] : kPiles) {
                const int count = registry.StateInt(there, state, -1);
                if (count >= 0 && count < most && (state != "growth" || petals))
                    return WithNumber(registry, there, state, count + 1);
            }
            static constexpr std::string_view kEggs[] = {"one_egg", "two_egg", "three_egg", "four_egg"};
            const auto eggs = std::ranges::find(kEggs, registry.StateString(there, "turtle_egg_count", ""));
            if (eggs != std::end(kEggs) && std::next(eggs) != std::end(kEggs)) {
                StateList states = registry.States(there);
                Put(states, "turtle_egg_count", std::string(*std::next(eggs)));
                return registry.Intern(name, std::move(states));
            }
            return std::nullopt;
        }

        // A lichen that spreads to one more side of its cell.
        std::optional<uint16_t> Overgrown(const Site& site, const BlockCell& cell, uint16_t there,
                                          uint16_t held, int face) {
            auto& registry = site.registry;
            const int grown = registry.StateInt(there, "multi_face_direction_bits", -1);
            if (grown < 0 || registry.Name(there) != registry.Name(held))
                return std::nullopt;
            for (const int side : {face, kDown, kUp, kNorth, kSouth, kWest, kEast})
                if (!(grown & kGrownOver[side]) &&
                    site.Holds(Beside(cell, Opposite(side)), side, Hold::WholeOrLeaves))
                    return WithNumber(registry, there, "multi_face_direction_bits", grown | kGrownOver[side]);
            return std::nullopt;
        }

        // Signs, banners and coral fans are another block on a wall.
        uint16_t OnFace(const BlockRegistry& registry, uint16_t block, int face) {
            if (face < kNorth)
                return block;
            std::string name = registry.Name(block);
            for (const auto& [standing, hanging] :
                 {std::pair<std::string_view, std::string_view>{"standing_sign", "wall_sign"},
                  {"standing_banner", "wall_banner"},
                  {"coral_fan", "coral_wall_fan"}})
                if (name.ends_with(standing)) {
                    name.replace(name.size() - standing.size(), standing.size(), hanging);
                    return registry.Default(name).value_or(block);
                }
            return block;
        }

        bool IsWall(std::string_view name) {
            return name.ends_with("_wall") || name == "border_block";
        }

        bool IsFence(std::string_view name) {
            return name.ends_with("_fence");
        }

        bool IsPane(std::string_view name) {
            return name.ends_with("glass_pane") || name.ends_with("_bars");
        }

        bool IsGate(std::string_view name) {
            return name.ends_with("fence_gate");
        }

        // Whether a gate closes the way between the blocks on this side of it and the opposite one.
        bool GateRunsTo(const BlockRegistry& registry, uint16_t gate, int side) {
            const std::string facing = registry.StateString(gate, "minecraft:cardinal_direction", "south");
            return (facing == "north" || facing == "south") == (side >= kWest);
        }

        // Whether a fence, a pane or a wall reaches out to the block on this side of it.
        bool Joins(const Site& site, const BlockCell& cell, std::string_view name, int side) {
            const BlockCell beside = Beside(cell, side);
            const auto block = site.At(beside);
            if (!block)
                return false;
            const std::string_view other = Bare(site.registry, *block);
            if (IsFence(name) && IsFence(other))
                return name.contains("nether_brick") == other.contains("nether_brick");
            if (IsGate(other))
                return !IsPane(name) && GateRunsTo(site.registry, *block, side);
            if (!IsFence(name) && (IsWall(other) || IsPane(other)))
                return true;
            if (other.ends_with("leaves") || other.ends_with("pumpkin") || other.ends_with("shulker_box") ||
                other == "melon_block" || other == "barrier")
                return false;
            return site.Fills(beside, Opposite(side), kWholeFace);
        }

        bool IsTrue(const BlockRegistry& registry, uint16_t block, std::string_view state) {
            return registry.StateInt(block, state, 0) != 0;
        }

        uint16_t WithText(BlockRegistry& registry, uint16_t block, const std::string& key,
                          std::string_view value) {
            StateList states = registry.States(block);
            Put(states, key, std::string(value));
            return registry.Intern(registry.Name(block), std::move(states));
        }

        std::string WallArm(int side) {
            return "wall_connection_type_" + std::string(kFaceName[side]);
        }

        // The arms of a wall are as high as its cell where the block above covers them, and the post
        // stands unless the wall runs straight on.
        uint16_t ShapedWall(const Site& site, const BlockCell& cell, uint16_t wall) {
            static constexpr Patch kArm[] = {{},           {},           {7, 9, 0, 8}, {7, 9, 8, 16},
                                             {0, 8, 7, 9}, {8, 16, 7, 9}};
            auto& registry = site.registry;
            const BlockCell above = Beside(cell, kUp);
            std::array<std::string, 6> arms;
            for (int side = kNorth; side <= kEast; ++side) {
                arms[side] = registry.StateString(wall, WallArm(side), "none");
                if (arms[side] != "none")
                    arms[side] = site.Fills(above, kDown, kArm[side]) ? "tall" : "short";
                wall = WithText(registry, wall, WallArm(side), arms[side]);
            }
            const auto through = [&](int side) {
                return arms[side] != "none" && arms[side] == arms[Opposite(side)];
            };
            const bool straight = (through(kNorth) && arms[kWest] == arms[kEast]) ||
                                  (through(kWest) && arms[kNorth] == arms[kSouth]);
            const bool tall =
                (through(kNorth) && arms[kNorth] == "tall") || (through(kWest) && arms[kWest] == "tall");
            const auto upper = site.At(above);
            const bool under =
                upper && (IsWall(Bare(registry, *upper)) ? IsTrue(registry, *upper, "wall_post_bit")
                                                         : site.Fills(above, kDown, kMiddle));
            return WithNumber(registry, wall, "wall_post_bit", !straight || (under && !tall));
        }

        int StairFacing(const BlockRegistry& registry, uint16_t stair) {
            static constexpr int kFacing[4] = {kEast, kWest, kSouth, kNorth};
            return kFacing[registry.StateInt(stair, "weirdo_direction", 0) & 3];
        }

        // The stairs beside, when they stand the same way up.
        std::optional<int> StairBeside(const Site& site, const BlockCell& cell, uint16_t stair, int side) {
            const auto block = site.At(Beside(cell, side));
            if (!block || !Bare(site.registry, *block).ends_with("stairs") ||
                IsTrue(site.registry, *block, "upside_down_bit") !=
                    IsTrue(site.registry, stair, "upside_down_bit"))
                return std::nullopt;
            return StairFacing(site.registry, *block);
        }

        std::string_view StairCorner(const Site& site, const BlockCell& cell, uint16_t stair) {
            const int facing = StairFacing(site.registry, stair);
            const int left = Opposite(Clockwise(facing));
            const auto across = [&](std::optional<int> other) {
                return other && *other != facing && *other != Opposite(facing);
            };
            if (const auto high = StairBeside(site, cell, stair, facing); across(high))
                return *high == left ? "outer_left" : "outer_right";
            if (const auto low = StairBeside(site, cell, stair, Opposite(facing)); across(low))
                return *low == left ? "inner_left" : "inner_right";
            return "none";
        }

        bool IsWire(std::string_view name) {
            return name == "redstone_wire";
        }

        // Whether the wire beside, on this side of it, reaches out to a block with power.
        bool LeadsWire(const BlockRegistry& registry, uint16_t block, int side) {
            const std::string_view name = Bare(registry, block);
            if (name.ends_with("powered_repeater"))
                return GateRunsTo(registry, block, side == kNorth || side == kSouth ? kWest : kNorth);
            if (name == "observer")
                return registry.StateString(block, "minecraft:facing_direction", "") == kFaceName[side];
            return IsWire(name) || name.ends_with("redstone_torch") || name.ends_with("button") ||
                   name.ends_with("pressure_plate") || name.ends_with("powered_comparator") ||
                   name.ends_with("piston") || name.ends_with("sculk_sensor") ||
                   name.ends_with("lightning_rod") || name.starts_with("daylight_detector") ||
                   Among(name, {"lever", "redstone_block", "target", "trapped_chest", "lectern",
                                "detector_rail", "jukebox", "tripwire_hook"});
        }

        // A wire runs to its neighbours, straight on from a single one and to all sides from none.
        uint16_t ShapedWire(const Site& site, const BlockCell& cell, uint16_t wire) {
            std::array<std::string_view, 6> arms;
            arms.fill("none");
            int count = 0, last = kNorth;
            for (int side = kNorth; side <= kEast; ++side) {
                const BlockCell beside = Beside(cell, side);
                const auto block = site.At(beside);
                if (!block)
                    continue;
                if (LeadsWire(site.registry, *block, side) ||
                    (!site.Opaque(beside) && IsWire(site.NameAt(Beside(beside, kDown)))))
                    arms[side] = "side";
                else if (!site.Opaque(Beside(cell, kUp)) && IsWire(site.NameAt(Beside(beside, kUp))))
                    arms[side] = "up";
                else
                    continue;
                ++count;
                last = side;
            }
            for (int side = kNorth; side <= kEast; ++side) {
                if (count == 0 || (count == 1 && side == Opposite(last)))
                    arms[side] = "side";
                wire = WithText(site.registry, wire, "redstone_" + std::string(kFaceName[side]), arms[side]);
            }
            return wire;
        }

        // The block as its neighbours on these sides, or the one above it, make it.
        uint16_t Settled(const Site& site, const BlockCell& cell, uint16_t block,
                         std::initializer_list<int> sides) {
            auto& registry = site.registry;
            const std::string_view name = Bare(registry, block);
            if (IsWall(name)) {
                for (const int side : sides)
                    if (side >= kNorth)
                        block = WithText(registry, block, WallArm(side),
                                         Joins(site, cell, name, side) ? "short" : "none");
                return ShapedWall(site, cell, block);
            }
            if (name.ends_with("stairs"))
                return registry.HasState(block, "minecraft:corner")
                           ? WithText(registry, block, "minecraft:corner", StairCorner(site, cell, block))
                           : block;
            if (IsWire(name))
                return ShapedWire(site, cell, block);
            if (name == "trip_wire") {
                for (const int side : sides)
                    if (side >= kNorth)
                        block = WithNumber(registry, block,
                                           "minecraft:connection_" + std::string(kFaceName[side]),
                                           site.NameAt(Beside(cell, side)) == "trip_wire");
                return block;
            }
            if (name == "chorus_plant") {
                for (const int side : sides) {
                    const std::string_view other = site.NameAt(Beside(cell, side));
                    block =
                        WithNumber(registry, block, "minecraft:connection_" + std::string(kFaceName[side]),
                                   other.starts_with("chorus") || (side == kDown && other == "end_stone"));
                }
                return block;
            }
            if (IsGate(name)) {
                const auto wall = [&](int side) {
                    return IsWall(site.NameAt(Beside(cell, side)));
                };
                const int along = GateRunsTo(registry, block, kWest) ? kWest : kNorth;
                return WithNumber(registry, block, "in_wall_bit", wall(along) || wall(Opposite(along)));
            }
            if (IsFence(name) || IsPane(name))
                for (const int side : sides)
                    if (side >= kNorth)
                        block = WithNumber(registry, block,
                                           "minecraft:connection_" + std::string(kFaceName[side]),
                                           Joins(site, cell, name, side));
            return block;
        }

        // Where a rail with this direction leads.
        std::array<BlockCell, 2> RailEnds(int direction) {
            static constexpr std::array<BlockCell, 2> kEnds[] = {
                {{{0, 0, -1}, {0, 0, 1}}}, {{{-1, 0, 0}, {1, 0, 0}}}, {{{-1, 0, 0}, {1, 1, 0}}},
                {{{-1, 1, 0}, {1, 0, 0}}}, {{{0, 1, -1}, {0, 0, 1}}}, {{{0, 0, -1}, {0, 1, 1}}},
                {{{1, 0, 0}, {0, 0, 1}}},  {{{-1, 0, 0}, {0, 0, 1}}}, {{{-1, 0, 0}, {0, 0, -1}}},
                {{{1, 0, 0}, {0, 0, -1}}}};
            return kEnds[direction >= 0 && direction < static_cast<int>(std::size(kEnds)) ? direction : 0];
        }

        // The rails around one, and how it turns to them.
        class Rails {
        public:
            explicit Rails(Site& site) : site(site) {}

            void Lay(const BlockCell& cell) {
                std::vector<BlockCell> around;
                for (int side = kNorth; side <= kEast; ++side)
                    if (const auto rail = Near(Beside(cell, side)); rail && Accepts(*rail, cell))
                        around.push_back(*rail);
                Turn(cell, around);
                for (const auto& rail : LinksOf(cell, false))
                    if (Accepts(rail, cell)) {
                        auto links = LinksOf(rail, true);
                        if (!std::ranges::contains(links, cell))
                            links.push_back(cell);
                        Turn(rail, links);
                    }
            }

        private:
            int Direction(const BlockCell& cell) const {
                const auto block = site.At(cell);
                return block ? site.registry.StateInt(*block, "rail_direction", -1) : -1;
            }
            // A rail leads to one a block higher or lower as well.
            std::optional<BlockCell> Near(const BlockCell& cell) const {
                for (const BlockCell& at : {cell, Beside(cell, kUp), Beside(cell, kDown)})
                    if (Direction(at) >= 0)
                        return at;
                return std::nullopt;
            }
            std::vector<BlockCell> LinksOf(const BlockCell& cell, bool mutual) const {
                std::vector<BlockCell> links;
                for (const auto& [x, y, z] : RailEnds(Direction(cell))) {
                    const auto rail = Near({cell[0] + x, cell[1] + y, cell[2] + z});
                    if (rail &&
                        (!mutual || std::ranges::any_of(RailEnds(Direction(*rail)), [&](const auto& back) {
                            return (*rail)[0] + back[0] == cell[0] && (*rail)[2] + back[2] == cell[2];
                        })))
                        links.push_back(*rail);
                }
                return links;
            }
            bool Accepts(const BlockCell& rail, const BlockCell& cell) const {
                const auto links = LinksOf(rail, true);
                return links.size() < 2 || std::ranges::contains(links, cell);
            }
            void Turn(const BlockCell& cell, const std::vector<BlockCell>& links) {
                std::array<const BlockCell*, 6> to{};
                for (const auto& link : links)
                    for (int side = kNorth; side <= kEast; ++side)
                        if (const auto beside = Beside(cell, side);
                            beside[0] == link[0] && beside[2] == link[2])
                            to[side] = &link;
                const bool along = to[kNorth] || to[kSouth], across = to[kWest] || to[kEast];
                const bool curves = Bare(site.registry, *site.At(cell)) == "rail";
                int direction = 0;
                if (along && across && curves)
                    direction = to[kSouth] ? (to[kEast] ? 6 : 7) : (to[kEast] ? 9 : 8);
                else if (across && !along)
                    direction = Above(cell, to[kEast]) ? 2 : Above(cell, to[kWest]) ? 3 : 1;
                else if (along)
                    direction = Above(cell, to[kNorth]) ? 4 : Above(cell, to[kSouth]) ? 5 : 0;
                site.Put(cell, WithNumber(site.registry, *site.At(cell), "rail_direction", direction));
            }
            static bool Above(const BlockCell& cell, const BlockCell* rail) {
                return rail && (*rail)[1] > cell[1];
            }

            Site& site;
        };

        // The door opens at its right side when a solid block or the left half of a pair is there.
        bool HingesRight(const Site& site, const BlockCell& cell, int look) {
            const BlockCell left = Beside(cell, Opposite(Clockwise(look))),
                            right = Beside(cell, Clockwise(look));
            const auto solid = [&](const BlockCell& side) {
                return int(site.Opaque(side)) + int(site.Opaque(Beside(side, kUp)));
            };
            const auto door = [&](const BlockCell& side) {
                const std::string_view name = site.NameAt(side);
                return name.ends_with("door") && !name.ends_with("trapdoor");
            };
            return (door(left) && !door(right)) || solid(right) > solid(left);
        }

        // Grass keeps growing in the snow that falls on it; other things in the cell keep it out.
        bool CoveredBySnow(const BlockRegistry& registry, uint16_t block) {
            return block == BlockRegistry::kAir ||
                   Among(Bare(registry, block), {"short_grass", "fern", "bush", "crimson_roots",
                                                 "warped_roots", "nether_sprouts", "short_dry_grass"});
        }

        // The states that come from the cell and what is around it, not from the click.
        uint16_t InPlace(const Site& site, const BlockCell& cell, uint16_t block, uint16_t before, bool wet) {
            auto& registry = site.registry;
            const std::string_view name = Bare(registry, block);
            if (name == "snow_layer")
                return WithNumber(registry, block, "covered_bit", before != BlockRegistry::kAir);
            if (name == "sea_pickle")
                return WithNumber(registry, block, "dead_bit", !wet);
            if (name.ends_with("campfire"))
                return WithNumber(registry, block, "extinguished", wet);
            if (name == "bamboo")
                return registry.Default("minecraft:bamboo_sapling").value_or(block);
            if (!wet && name.contains("coral") && !name.starts_with("dead_") &&
                (name.ends_with("fan") || name.ends_with("block")))
                return Carry(registry, block,
                             registry.Default("minecraft:dead_" + std::string(name)).value_or(block));
            return block;
        }

        // The blocks of a placement and those around it that change with it.
        std::vector<PlacedBlock> WithNeighbours(const Site& site) {
            Site after = site;
            const auto settle = [&](const BlockCell& cell, int side) {
                const auto before = after.At(cell);
                if (!before || std::ranges::contains(site.placed, cell, &PlacedBlock::cell))
                    return;
                if (const uint16_t settled = Settled(after, cell, *before, {side}); settled != *before)
                    after.Put(cell, settled);
            };
            for (const auto& [cell, block] : site.placed)
                for (int side = kDown; side <= kEast; ++side) {
                    const BlockCell beside = Beside(cell, side);
                    settle(beside, Opposite(side));
                    for (const int step : {kDown, kUp}) // wires climb a block
                        if (side >= kNorth && IsWire(site.NameAt(Beside(beside, step))))
                            settle(Beside(beside, step), Opposite(side));
                }
            return after.placed;
        }
    }

    bool MakesRoom(const BlockRegistry& registry, uint16_t block) {
        if (block == BlockRegistry::kAir)
            return true;
        const std::string_view name = Bare(registry, block);
        constexpr int kFullCell = 7;
        return blocks::find(name).replaceable ||
               (name == "snow_layer" && registry.StateInt(block, "height", 0) < kFullCell);
    }

    int Looking(float yaw) {
        switch (static_cast<int>(std::floor(yaw / 90.0f + 0.5f)) & 3) {
        case 0:
            return kSouth;
        case 1:
            return kWest;
        case 2:
            return kNorth;
        default:
            return kEast;
        }
    }

    std::optional<OtherHalf> OtherHalfOf(BlockRegistry& registry, uint16_t block) {
        if (const int upper = registry.StateInt(block, "upper_block_bit", -1); upper >= 0)
            return OtherHalf{{0, upper ? -1 : 1, 0}, WithNumber(registry, block, "upper_block_bit", !upper)};
        const int head = registry.StateInt(block, "head_piece_bit", -1);
        if (head < 0)
            return std::nullopt;
        const std::string facing = registry.StateString(block, "minecraft:cardinal_direction", "");
        const auto* named = std::ranges::find(kFaceName, facing);
        const int direction = registry.StateInt(block, "direction", -1);
        static constexpr int kFacing[4] = {kSouth, kWest, kNorth, kEast};
        if (named == std::end(kFaceName) && direction < 0)
            return std::nullopt;
        const auto& [x, y, z] =
            kStep[direction >= 0 ? kFacing[direction & 3] : static_cast<int>(named - std::begin(kFaceName))];
        return OtherHalf{{head ? -x : x, 0, head ? -z : z},
                         WithNumber(registry, block, "head_piece_bit", !head)};
    }

    bool IsOtherHalf(const BlockRegistry& registry, uint16_t block, const OtherHalf& half) {
        const auto same = [&](std::string_view key) {
            return registry.StateInt(block, key, -1) == registry.StateInt(half.block, key, -1);
        };
        return registry.Name(block) == registry.Name(half.block) && same("upper_block_bit") &&
               same("head_piece_bit");
    }

    uint16_t OrientedState(BlockRegistry& registry, uint16_t base, const PlacementAim& aim) {
        const int face = aim.face;
        if (face < kDown || face > kEast)
            return base;
        const std::string name = registry.Name(base);
        const std::string bare = name.substr(name.find(':') + 1);
        StateList states = registry.States(base);
        const int look = Looking(aim.yaw);
        const int look3d = Looking3d(aim);
        const bool top = face == kDown || (face != kUp && aim.clickY > 0.5);

        if (Has(states, "upper_block_bit"))
            Put(states, "upper_block_bit", false);
        if (Has(states, "head_piece_bit"))
            Put(states, "head_piece_bit", false);
        if (Has(states, "pillar_axis") && bare != "quartz_block")
            Put(states, "pillar_axis", std::string(face <= kUp ? "y" : face <= kSouth ? "z" : "x"));
        // Most blocks turn their front to the player; campfires take the way the player looks, anvils lie
        // across it, and a door is numbered a quarter turn clockwise of the way it faces.
        int facing = Opposite(look);
        if (bare.contains("anvil"))
            facing = Opposite(Clockwise(look));
        else if (bare.ends_with("door") && !bare.ends_with("trapdoor"))
            facing = Clockwise(look);
        else if (bare.ends_with("campfire") || bare == "calibrated_sculk_sensor" || bare == "bed" ||
                 bare == "straw_bed")
            facing = look;
        else if ((bare == "shelf_mushroom" || bare == "tripwire_hook") && face >= kNorth)
            facing = face;
        else if (bare == "cocoa" && face >= kNorth)
            facing = Opposite(face);
        else if (Has(states, "attachment") && face >= kNorth)
            facing = face;
        if (Has(states, "minecraft:cardinal_direction"))
            Put(states, "minecraft:cardinal_direction", std::string(kFaceName[facing]));
        if (Has(states, "direction"))
            Put(states, "direction",
                bare.ends_with("trapdoor") ? 5 - Opposite(look) // north 3, south 2, west 1, east 0
                                           : Legacy(facing));
        if (Has(states, "weirdo_direction"))
            Put(states, "weirdo_direction", Weirdo(look));
        if (Has(states, "upside_down_bit"))
            Put(states, "upside_down_bit", top);
        if (Has(states, "minecraft:vertical_half"))
            Put(states, "minecraft:vertical_half", std::string(top ? "top" : "bottom"));

        const auto facingFor = [&]() -> int {
            if (bare == "observer")
                return look3d;
            if (bare == "hopper")
                return face <= kUp ? kDown : Opposite(face);
            if (bare == "ladder" || bare.ends_with("frame") || bare.ends_with("lightning_rod") ||
                bare == "end_rod" || bare.contains("amethyst") || bare.ends_with("wall_sign") ||
                bare.ends_with("wall_banner") || bare.ends_with("button") || bare.ends_with("_head") ||
                bare.ends_with("_skull"))
                return face;
            if (bare.ends_with("hanging_sign") && face >= kNorth)
                return Opposite(LookingAlong(face, aim.yaw));
            if (bare.ends_with("glazed_terracotta") || bare.ends_with("hanging_sign"))
                return Opposite(look);
            // A piston numbers its sideways faces the other way round.
            if (bare.ends_with("piston") && look3d >= kNorth)
                return look3d;
            return Opposite(look3d);
        };
        if (Has(states, "facing_direction") && !bare.ends_with("_stem")) {
            int f = facingFor();
            if (bare == "end_rod") {
                // Horizontal rod states encode the base, vertical states encode the tip.
                if (f >= kNorth)
                    f = Opposite(f);
                if (aim.support && registry.Name(*aim.support) == name &&
                    registry.StateInt(*aim.support, "facing_direction", -1) == f)
                    f = Opposite(f);
            }
            Put(states, "facing_direction", static_cast<int32_t>(f));
        }
        if (bare == "crafter" && Has(states, "orientation")) {
            const int front = Opposite(look3d);
            const int top = front <= kUp ? Opposite(look) : kUp;
            Put(states, "orientation", std::string(kFaceName[front]) + "_" + std::string(kFaceName[top]));
        }
        if (Has(states, "minecraft:facing_direction"))
            Put(states, "minecraft:facing_direction", std::string(kFaceName[facingFor()]));
        if (Has(states, "minecraft:block_face"))
            Put(states, "minecraft:block_face", std::string(kFaceName[face]));
        if (Has(states, "torch_facing_direction")) {
            static const char* const kTorch[6] = {"top", "top", "south", "north", "east", "west"};
            Put(states, "torch_facing_direction", std::string(kTorch[face]));
        }
        if (Has(states, "lever_direction")) {
            // Wall levers face away from their support; floor and ceiling levers follow the player's axis.
            const bool eastWest = look == kWest || look == kEast;
            if (face == kUp || face == kDown)
                Put(states, "lever_direction",
                    std::string(face == kUp ? (eastWest ? "up_east_west" : "up_north_south")
                                            : (eastWest ? "down_east_west" : "down_north_south")));
            else
                Put(states, "lever_direction", std::string(kFaceName[face]));
        }
        if (Has(states, "vine_direction_bits")) {
            // The side the vine hangs on: the block it was placed against (1 south, 2 west, 4 north, 8 east).
            static const int32_t kVineSide[6] = {0, 0, 1, 4, 8, 2};
            Put(states, "vine_direction_bits", kVineSide[face]);
        }
        if (Has(states, "multi_face_direction_bits")) {
            Put(states, "multi_face_direction_bits", kGrownOver[face]);
        }
        Put(states, "coral_fan_direction", int32_t{look != kSouth});
        if (Has(states, "coral_direction") && face >= kNorth) {
            static const int32_t kCoral[6] = {0, 0, 2, 3, 0, 1};
            Put(states, "coral_direction", kCoral[face]);
        }
        if (Has(states, "ground_sign_direction") && !Has(states, "hanging"))
            Put(states, "ground_sign_direction", SignDirection(aim.yaw));
        if (Has(states, "hanging"))
            Put(states, "hanging", face == kDown || bare.starts_with("suspicious_"));
        if (Has(states, "attachment"))
            Put(states, "attachment",
                std::string(face == kUp     ? "standing"
                            : face == kDown ? "hanging"
                                            : "side"));
        Put(states, "persistent_bit", true);
        Put(states, "suspended_bit", true);
        Put(states, "tip", true);
        Put(states, "big_dripleaf_head", true);
        Put(states, "structure_block_type", std::string("save"));
        if (bare == "mushroom_stem")
            Put(states, "huge_mushroom_bits", int32_t{15});
        return Valid(registry, name, std::move(states), base);
    }

    uint16_t BlockOfItem(BlockRegistry& registry, std::string_view item) {
        static constexpr auto kOthers = std::to_array<NameRow<std::string_view>>({
            {"banner", "standing_banner"},
            {"beetroot", ""},
            {"beetroot_seeds", "beetroot"},
            {"carrot", "carrots"},
            {"cocoa_beans", "cocoa"},
            {"comparator", "unpowered_comparator"},
            {"dark_oak_sign", "darkoak_standing_sign"},
            {"glow_berries", "cave_vines"},
            {"melon_seeds", "melon_stem"},
            {"oak_sign", "standing_sign"},
            {"pitcher_pod", "pitcher_crop"},
            {"potato", "potatoes"},
            {"pumpkin_seeds", "pumpkin_stem"},
            {"redstone", "redstone_wire"},
            {"repeater", "unpowered_repeater"},
            {"string", "trip_wire"},
            {"sugar_cane", "reeds"},
            {"sweet_berries", "sweet_berry_bush"},
            {"torchflower_seeds", "torchflower_crop"},
            {"wheat", ""},
            {"wheat_seeds", "wheat"},
        });
        static_assert(strictlySorted<std::string_view>(kOthers));
        constexpr std::string_view kMinecraft = "minecraft:", kSign = "_sign";
        if (!item.starts_with(kMinecraft))
            return BlockRegistry::kAir;
        std::string name(item.substr(kMinecraft.size()));
        if (const auto* other = findByName<std::string_view>(kOthers, name))
            name = *other;
        else if (name.ends_with(kSign) && !name.ends_with("hanging_sign"))
            name.insert(name.size() - kSign.size(), "_standing");
        return registry.Default(std::string(kMinecraft) + name).value_or(BlockRegistry::kAir);
    }

    namespace {
        constexpr std::string_view kTurned[] = {"direction", "axis",        "orientation", "half",
                                                "face",      "upside_down", "attached",    "open_bit"};
    }

    PlacementPlan PlanPlacement(BlockRegistry& registry, uint16_t held, const PlacementClick& click,
                                const PlacementLevel& level) {
        PlacementPlan plan{.refused = true, .cell = click.cell};
        int face = click.face;
        const auto clicked = level.block(click.cell);
        if (!clicked || held == BlockRegistry::kAir || face < kDown || face > kEast)
            return plan;
        const auto show = [&](const Site& site, size_t placedCount) {
            plan.refused = false;
            plan.placedCount = placedCount;
            plan.blocks = WithNeighbours(site);
            return plan;
        };
        Site site(registry, level);
        if (const auto joined = Joined(registry, *clicked, held, face)) {
            site.Put(plan.cell, *joined);
            return show(site, 1);
        }
        std::optional<uint16_t> there = clicked;
        const std::string_view name = Bare(registry, held);
        const bool ontoPlant = !level.water(click.cell) && *clicked != BlockRegistry::kAir;
        const bool head = name.ends_with("_skull") || name.ends_with("_head");
        if (ontoPlant && MakesRoom(registry, *clicked) &&
            (name.ends_with("candle") || name.ends_with("coral_fan") || name.ends_with("hanging_sign")))
            return plan;
        if (MakesRoom(registry, *clicked) && !(head && ontoPlant)) {
            face = kUp; // what takes the place of a plant stands on the ground
        } else {
            plan.cell = Beside(click.cell, face);
            there = level.block(plan.cell);
            if (!there)
                return plan;
            if (const auto joined = Joined(registry, *there, held, -1)) {
                site.Put(plan.cell, *joined);
                return show(site, 1);
            }
        }
        if (head && face == kDown)
            return plan;
        if (const auto grown = Overgrown(site, plan.cell, *there, held, face)) {
            site.Put(plan.cell, *grown);
            return show(site, 1);
        }
        if (!MakesRoom(registry, *there) ||
            (*there != BlockRegistry::kAir && registry.Name(*there) == registry.Name(held)))
            return plan;

        const bool floats = Among(name, {"waterlily", "frog_spawn"});
        if (floats && level.water(plan.cell)) {
            plan.cell = Beside(plan.cell, kUp);
            there = level.block(plan.cell);
            if (there != BlockRegistry::kAir)
                return plan;
        }
        if (!registry.Name(held).starts_with("minecraft:")) {
            // How a block of the server turns is in its definition.
            plan.refused = false;
            if (!std::ranges::any_of(registry.States(held), [](const auto& state) {
                    return std::ranges::any_of(kTurned, [&](auto key) {
                        return state.first.contains(key);
                    });
                })) {
                plan.blocks = {{plan.cell, held}};
                plan.placedCount = 1;
            }
            return plan;
        }
        const bool wet = level.water(plan.cell);
        if (!wet && Among(name, {"kelp", "seagrass"}))
            return plan;
        if (wet && (name.ends_with("torch") || name.ends_with("candle") || name == "snow_layer" ||
                    name == "redstone_wire"))
            return plan;
        if (name == "snow_layer" && !CoveredBySnow(registry, *there))
            return plan;
        if (const Footing* footing = FootingOf(name); footing && !footing->free && !(head && ontoPlant)) {
            face = Fastened(site, *footing, plan.cell, face);
            if (face < 0)
                return plan;
        }
        const BlockCell below = Beside(plan.cell, kDown);
        if (name == "cactus")
            for (const int side : {kNorth, kSouth, kWest, kEast})
                if (site.Holds(Beside(plan.cell, side), Opposite(side), Hold::Anything))
                    return plan;
        if (name == "bamboo" && site.NameAt(below).starts_with("bamboo")) {
            plan.refused = false; // the server chooses how thick the stalk grows
            return plan;
        }
        const double x = click.feet[0] - plan.cell[0] - 0.5, y = click.feet[1] - plan.cell[1],
                     z = click.feet[2] - plan.cell[2] - 0.5;
        uint16_t block = OrientedState(
            registry, OnFace(registry, held, face),
            {.face = face,
             .clickY = click.height,
             .yaw = click.yaw,
             .feet = {x, y, z},
             .support = name == "end_rod" ? site.At(Beside(plan.cell, Opposite(face))) : std::nullopt});
        if (face == kDown && name.ends_with("hanging_sign") &&
            (click.sneaking || !site.Holds(Beside(plan.cell, kUp), kDown, Hold::Whole))) {
            // Both chains meet in one point under a fence: the sign turns like one on the ground.
            block = WithNumber(registry, OnFace(registry, held, kUp), "hanging", true);
            block = WithNumber(registry, block, "attached_bit", true);
            block = WithNumber(registry, block, "ground_sign_direction", SignDirection(click.yaw));
        }
        block = InPlace(site, plan.cell, block, *there, wet);

        site.Put(plan.cell, Settled(site, plan.cell, block, {kDown, kUp, kNorth, kSouth, kWest, kEast}));
        if (const auto other = OtherHalfOf(registry, *there); other && *there != BlockRegistry::kAir) {
            const BlockCell cell{plan.cell[0] + other->offset[0], plan.cell[1] + other->offset[1],
                                 plan.cell[2] + other->offset[2]};
            if (const auto half = level.block(cell); half && IsOtherHalf(registry, *half, *other))
                site.Put(cell, BlockRegistry::kAir);
        }
        if (const auto other = OtherHalfOf(registry, block);
            other && name != "pitcher_crop" && name != "pale_moss_carpet") {
            const BlockCell cell{plan.cell[0] + other->offset[0], plan.cell[1] + other->offset[1],
                                 plan.cell[2] + other->offset[2]};
            const auto beside = site.At(cell);
            const bool plant = !name.ends_with("bed") && !name.ends_with("door");
            if (!beside || !MakesRoom(registry, *beside) ||
                (plant && *beside != BlockRegistry::kAir && !level.water(cell)) ||
                (name.ends_with("bed") && !site.Holds(Beside(cell, kDown), kUp, Hold::Anything)))
                return plan;
            const bool door = name.ends_with("door");
            site.Put(cell, door ? WithNumber(registry, other->block, "door_hinge_bit",
                                             HingesRight(site, plan.cell, Looking(click.yaw)))
                                : other->block);
        }
        const size_t placedCount = site.placed.size();
        if (registry.HasState(block, "rail_direction"))
            Rails(site).Lay(plan.cell);
        return show(site, placedCount);
    }

    bool LeadsRedstoneWire(const BlockRegistry& registry, uint16_t block, int side) {
        return LeadsWire(registry, block, side);
    }
}
