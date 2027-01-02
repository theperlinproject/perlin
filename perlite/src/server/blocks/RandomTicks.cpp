#include "server/level/WorldLight.hpp"
#include "server/blocks/RandomTicks.hpp"
#include "server/blocks/FarmRules.hpp"
#include "server/level/WorldClock.hpp"
#include "server/level/Daylight.hpp"
#include "world/level/BetaLeaves.hpp"

#include "network/session/Session.hpp"
#include "server/Config.hpp"
#include "server/blocks/BlockDrops.hpp"
#include "server/blocks/Sponges.hpp"
#include "server/level/Dimensions.hpp"
#include "server/level/GameRules.hpp"
#include "server/level/Weather.hpp"
#include "server/player/PlayerList.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Waterlog.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"

#include "world/level/levelgen/feature/Trees.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace perlin::server {
    namespace {
        using Growth = BlockRules::Growth;

        int State(uint16_t block, std::string_view key) {
            return bedrock::Blocks::Get().Int(block, key).value_or(0);
        }
        uint16_t With(uint16_t block, std::string_view key, StateValue value) {
            return bedrock::Blocks::Get().With(block, key, value);
        }
        uint16_t Named(const std::string& name) {
            return BlockCatalog::Instance().DefaultBlock(name);
        }

        std::string NextCopperStage(const std::string& full) {
            const std::string n = full.substr(full.find(':') + 1);
            const std::string next = n.starts_with("weathered_") ? "oxidized_" + n.substr(10)
                                     : n.starts_with("exposed_") ? "weathered_" + n.substr(8)
                                     : n == "copper_block"       ? "exposed_copper"
                                                                 : "exposed_" + n;
            return BlockCatalog::Instance().Knows("minecraft:" + next) ? "minecraft:" + next : std::string();
        }

        // The world around a sapling. The changes stay here until the whole tree has found its place.
        class GrowingTree final : public bedrock::BlockEditor {
        public:
            GrowingTree(LevelBlocks& levelBlocks, int inDimension)
                : blocks(levelBlocks), dimension(inDimension) {}

            uint16_t Get(const bedrock::IVec3& p) const override {
                const BlockPos at{dimension, p.x, p.y, p.z};
                if (const auto change = changes.find(at); change != changes.end())
                    return change->second;
                return blocks.Read(at).value_or(outside);
            }
            void Set(const bedrock::IVec3& p, uint16_t block) override {
                const BlockPos at{dimension, p.x, p.y, p.z};
                if (!blocks.Read(at))
                    return;
                if (changes.insert_or_assign(at, block).second)
                    order.push_back(at);
            }
            bool Reaches(int y) const override {
                const DimensionRange range = RangeOf(dimension);
                return y >= range.minY && y <= range.MaxY();
            }
            void Write() const {
                for (const BlockPos& at : order) {
                    const uint16_t block = changes.at(at);
                    blocks.Write(at, bedrock::Blocks::Runtime(block));
                    if (block & bedrock::kFloodedBit)
                        blocks.WriteLiquid(at, Named("minecraft:water"));
                }
            }

        private:
            LevelBlocks& blocks;
            int dimension;
            uint16_t outside = Named("minecraft:bedrock");
            std::unordered_map<BlockPos, uint16_t, BlockPosHash> changes;
            std::vector<BlockPos> order;
        };

        bool NeedsFourSaplings(std::string_view wood) {
            return wood == "dark_oak" || wood == "pale_oak";
        }

        std::optional<bedrock::TreeKind> TreeOf(std::string_view wood, bool square,
                                                bedrock::MersenneTwister& random) {
            using Kind = bedrock::TreeKind;
            if (wood == "oak")
                return random.NextInt(10) == 9   ? Kind::FancyOak
                       : random.NextInt(12) == 0 ? Kind::OakWithVines
                                                 : Kind::Oak;
            if (wood == "birch")
                return Kind::Birch;
            if (wood == "spruce")
                return square                    ? Kind::GiantSpruce
                       : random.NextInt(12) == 0 ? Kind::SpruceWithVines
                                                 : Kind::Spruce;
            if (wood == "jungle")
                return square                    ? Kind::GiantJungle
                       : random.NextInt(12) == 0 ? Kind::PlantedJungleWithVines
                                                 : Kind::PlantedJungle;
            if (wood == "acacia")
                return Kind::Acacia;
            if (wood == "cherry")
                return Kind::Cherry;
            if (wood == "mangrove")
                return random.NextInt(100) < 85 ? Kind::TallMangrove : Kind::Mangrove;
            if (wood == "poplar")
                return std::array{Kind::OrangePoplar, Kind::RedPoplar,
                                  Kind::YellowPoplar}[static_cast<size_t>(random.NextInt(3))];
            if (wood == "dark_oak" && square)
                return random.NextInt(6) == 0 ? Kind::DarkOakWithVines : Kind::DarkOak;
            if (wood == "pale_oak" && square)
                return Kind::PaleOak;
            return std::nullopt;
        }
    }

    RandomTicks::RandomTicks(const ServerConfig& config, const Dimensions& dimensions,
                             const PlayerList& players, LevelBlocks& blocks, const BlockRuleTable& table,
                             const GameRules& rules, const Weather& weather, const WorldClock& clock,
                             BlockDrops& drops, Sponges& sponges)
        : config(config), dimensions(dimensions), players(players), blocks(blocks), table(table),
          rules(rules), weather(weather), clock(clock), drops(drops), sponges(sponges),
          betaState(static_cast<uint32_t>(config.seed)) {}

    bool RandomTicks::Chance(int oneIn) {
        return oneIn <= 1 || rng() % static_cast<uint32_t>(oneIn) == 0;
    }

    const BlockRules& RandomTicks::RulesAt(const BlockPos& at) const {
        static const BlockRules kSolid{};
        const auto block = blocks.Read(at);
        return block ? table[*block] : kSolid;
    }

    void RandomTicks::Tick() {
        const int speed = rules.Value("randomtickspeed");
        const int radius = static_cast<int>(std::clamp<uint32_t>(config.tickDistance, 1, 12));
        for (int dimension = 0; speed > 0 && dimension < kDimensionCount; ++dimension) {
            const ChunkManager* world = dimensions.Loaded(dimension);
            if (!world)
                continue;
            std::vector<std::pair<int, int>> nearby;
            for (const Session* s : players.In(dimension)) {
                const int cx = static_cast<int>(std::floor(s->X())) >> 4;
                const int cz = static_cast<int>(std::floor(s->Z())) >> 4;
                for (int dx = -radius; dx <= radius; dx++)
                    for (int dz = -radius; dz <= radius; dz++)
                        nearby.emplace_back(cx + dx, cz + dz);
            }
            std::ranges::sort(nearby);
            nearby.erase(std::ranges::unique(nearby).begin(), nearby.end());
            const DimensionRange range = RangeOf(dimension);
            const bool beta = config.Beta() && dimension == kOverworld;
            for (const auto& [cx, cz] : nearby) {
                const ChunkColumn* column = world->Column(cx, cz);
                if (!column)
                    continue;
                if (beta) {
                    // Beta samples a whole 128-high column, including flowing
                    // cave lava that has never received a neighbour update.
                    for (int pass = 0; pass < speed; ++pass)
                        for (int i = 0; i < 80; ++i) {
                            betaState = betaState * 3u + 1013904223u;
                            const int x = (betaState >> 2) & 15, z = (betaState >> 10) & 15;
                            const int y = (betaState >> 18) & 127;
                            const uint16_t id = column->Get(x, y, z);
                            const auto& rule = table[id];
                            const BlockPos at{dimension, cx * 16 + x, y, cz * 16 + z};
                            if (rule.flowing)
                                blocks.Schedule(BlockTick::Flow, at, 1);
                            else if (rule.growth != Growth::None)
                                TickBlock(at, id);
                        }
                    continue;
                }
                for (int i = 0; i < range.SectionCount() * speed; i++) {
                    const uint32_t r = rng();
                    const int x = static_cast<int>(r & 15), z = static_cast<int>((r >> 4) & 15);
                    const int y = range.minY + i / speed * 16 + static_cast<int>((r >> 8) & 15);
                    const uint16_t block = column->Get(x, y, z);
                    if (table[block].growth != Growth::None)
                        TickBlock({dimension, cx * 16 + x, y, cz * 16 + z}, block);
                }
            }
        }
    }

    void RandomTicks::TickBlock(const BlockPos& at, uint16_t block) {
        switch (table[block].growth) {
        case Growth::None:
            return;
        case Growth::Crop:
            return GrowCrop(at, block);
        case Growth::Pitcher:
            if (!config.Beta() && config.generator != "java" && State(block, "growth") < 4 &&
                !bedrock::Blocks::Get().Flag(block, "upper_block_bit") &&
                Chance(GrowthInterval(at, block)) && GrowthLight(at))
                GrowPitcher(at, block);
            return;
        case Growth::Stem:
            return GrowStem(at, block);
        case Growth::Farmland:
            return DryFarmland(at, block);
        case Growth::Sapling:
            return GrowSapling(at, block);
        case Growth::Grass:
        case Growth::Mycelium:
            return SpreadGrass(at, block);
        case Growth::Reeds:
        case Growth::Cactus:
            return GrowColumn(at, block);
        case Growth::Leaves:
            return DecayLeaves(at, block);
        case Growth::Berry:
            return Raise(at, block, "growth", 3, 5);
        case Growth::Wart:
            return Raise(at, block, "age", 3, 10);
        case Growth::Cocoa:
            return Raise(at, block, "age", 2, 5);
        case Growth::Kelp:
            return GrowKelp(at, block);
        case Growth::Copper:
            return AgeCopper(at, block);
        case Growth::Budding:
            return GrowAmethyst(at);
        case Growth::WetSponge:
            return sponges.DryInHeat(at);
        }
    }

    void RandomTicks::Raise(const BlockPos& at, uint16_t block, const char* state, int limit, int oneIn) {
        const int value = State(block, state);
        if (value < limit && Chance(oneIn))
            blocks.Write(at, With(block, state, static_cast<int32_t>(value + 1)));
    }

    bool RandomTicks::GrowthLight(const BlockPos& at) const {
        if (config.Beta() || config.generator == "java")
            return true;
        const auto* world = dimensions.Loaded(at.dimension);
        if (!world)
            return false;
        const auto sun = Daylight::at(clock.TimeOfDay(), rules.Value("dodaylightcycle") != 0,
                                      weather.Raining(), weather.Thundering());
        const int sky = at.dimension == kOverworld ? 15 - sun.darkening : 0;
        return lighting::measure<9>(*world, table, at, sky) >= 9;
    }

    int RandomTicks::GrowthInterval(const BlockPos& at, uint16_t block) const {
        const auto& states = bedrock::Blocks::Get();
        return farm::growthInterval([&](int x, int z) {
            const auto pos = at.Offset(x, 0, z);
            const auto soil = blocks.Read(pos.Down());
            const bool field = soil && table[*soil].growth == Growth::Farmland;
            const auto plant = blocks.Read(pos);
            return farm::Plot{field, field && State(*soil, "moisturized_amount") > 0,
                              plant && states.SameKind(*plant, block)};
        });
    }

    bool RandomTicks::SetGrowth(const BlockPos& at, uint16_t block, int age) {
        const bool flower = age == 7 && bedrock::Blocks::Get().NameIs(block, "minecraft:torchflower_crop");
        const auto next = flower ? Named("minecraft:torchflower") : With(block, "growth", int32_t(age));
        if (next == BlockRegistry::kAir || next == block)
            return false;
        blocks.Write(at, next);
        return true;
    }

    bool RandomTicks::GrowPitcher(const BlockPos& at, uint16_t block) {
        const auto& all = bedrock::Blocks::Get();
        const int age = State(block, "growth");
        const auto above = blocks.Read(at.Up());
        const bool hasTop = above && all.SameKind(*above, block) && all.Flag(*above, "upper_block_bit");
        if (RulesAt(at.Down()).growth != Growth::Farmland ||
            !farm::canGrowPitcher(age, all.Flag(block, "upper_block_bit"), above == BlockRegistry::kAir, hasTop))
            return false;
        const auto lower = With(block, "growth", int32_t(age + 1));
        if (lower == block || lower == BlockRegistry::kAir)
            return false;
        if (age >= 2) {
            const auto upper = With(lower, "upper_block_bit", true);
            if (upper == BlockRegistry::kAir || !all.Flag(upper, "upper_block_bit"))
                return false;
            blocks.Write(at.Up(), upper);
        }
        blocks.Write(at, lower);
        return true;
    }

    void RandomTicks::GrowCrop(const BlockPos& at, uint16_t block) {
        const int age = State(block, "growth");
        if (age >= 7 || RulesAt(at.Down()).growth != Growth::Farmland)
            return;
        if (config.Beta() || config.generator == "java") {
            Raise(at, block, "growth", 7, State(*blocks.Read(at.Down()), "moisturized_amount") > 0 ? 3 : 6);
            return;
        }
        if (Chance(GrowthInterval(at, block)) && GrowthLight(at))
            SetGrowth(at, block, age + 1);
    }

    void RandomTicks::GrowStem(const BlockPos& at, uint16_t block) {
        const bool native = !config.Beta() && config.generator != "java";
        if (native && (State(block, "facing_direction") != 0 ||
                       RulesAt(at.Down()).growth != Growth::Farmland))
            return;
        const int age = State(block, "growth");
        if (!Chance(native ? GrowthInterval(at, block) : 3) || !GrowthLight(at))
            return;
        if (age < 7) {
            SetGrowth(at, block, age + 1);
            return;
        }
        const bool pumpkin = bedrock::Blocks::Get().NameIs(block, "minecraft:pumpkin_stem");
        const uint16_t fruit = Named(pumpkin ? "minecraft:pumpkin" : "minecraft:melon_block");
        if (fruit == BlockRegistry::kAir)
            return;
        if (!native)
            for (int face = 2; face < 6; face++)
                if (const auto beside = blocks.Read(at.Beside(face));
                    beside && bedrock::Blocks::Get().SameKind(*beside, fruit))
                    return;
        const int face = 2 + static_cast<int>(rng() % 4);
        const BlockPos spot = at.Beside(face);
        if (!IsAir(spot) || !RulesAt(spot.Down()).Is(BlockRules::StemGround))
            return;
        blocks.Write(spot, fruit);
        blocks.Write(at, With(block, "facing_direction", static_cast<int32_t>(face)));
    }

    void RandomTicks::DryFarmland(const BlockPos& at, uint16_t block) {
        const bool native = !config.Beta() && config.generator != "java";
        bool wet = native ? weather.RainAt(at.dimension, at.x, at.y + 1, at.z)
                          : weather.Raining() && at.dimension == kOverworld;
        for (int dx = -4; dx <= 4 && !wet; dx++)
            for (int dz = -4; dz <= 4 && !wet; dz++)
                for (int dy = 0; dy <= 1 && !wet; dy++) {
                    const auto pos = at.Offset(dx, dy, dz);
                    wet = RulesAt(pos).fluid == BlockRules::Fluid::Water ||
                          (native && table[blocks.ReadLiquid(pos)].fluid == BlockRules::Fluid::Water);
                }
        const int moisture = State(block, "moisturized_amount");
        if (wet) {
            if (moisture < 7)
                blocks.Write(at, With(block, "moisturized_amount", static_cast<int32_t>(7)));
        } else if (moisture > 0) {
            blocks.Write(at, With(block, "moisturized_amount", static_cast<int32_t>(moisture - 1)));
        } else if (const Growth above = RulesAt(at.Up()).growth;
                   above != Growth::Crop && above != Growth::Pitcher && above != Growth::Stem) {
            blocks.Write(at, Named("minecraft:dirt"));
        }
    }

    bool RandomTicks::Till(const BlockPos& at, bool& wear) {
        const auto block = blocks.Read(at);
        if (!block || config.Beta() || config.generator == "java")
            return false;
        const auto& name = bedrock::Blocks::Get().NameOf(*block);
        const bool rooted = name == "minecraft:dirt_with_roots" || name == "minecraft:rooted_dirt";
        const bool clear = rooted || name == "minecraft:coarse_dirt";
        if (!clear && name != "minecraft:dirt" && name != "minecraft:grass_block" &&
            name != "minecraft:grass_path" && name != "minecraft:dirt_path")
            return false;
        const auto result = Named(clear ? "minecraft:dirt" : "minecraft:farmland");
        if (result == BlockRegistry::kAir)
            return false;
        blocks.Write(at, result);
        wear = !rooted;
        if (rooted)
            drops.Harvest(at.Up(), "minecraft:hanging_roots", 1);
        return true;
    }

    bool RandomTicks::Fertilize(const BlockPos& at, bool creative) {
        const auto block = blocks.Read(at);
        if (!block || config.Beta())
            return false;
        const auto& all = bedrock::Blocks::Get();
        if (all.NameIs(*block, "minecraft:shelf_mushroom")) {
            if (State(*block, "growth") >= 1)
                return false;
            const auto next = With(*block, "growth", int32_t(1));
            if (next == *block || next == BlockRegistry::kAir)
                return false;
            blocks.Write(at, next);
            return true;
        }
        const auto kind = table[*block].growth;
        if (kind != Growth::Sapling) {
            if (config.generator == "java")
                return false;
            if (kind == Growth::Pitcher)
                return GrowPitcher(at, *block);
            if (kind == Growth::Reeds) {
                auto top = at;
                int height = 1;
                while (height < 3 && RulesAt(top.Up()).growth == Growth::Reeds) {
                    top = top.Up();
                    ++height;
                }
                for (int i = 1; height < 3 && RulesAt(at.Down(i)).growth == Growth::Reeds; ++i)
                    ++height;
                const auto cane = Named("minecraft:reeds");
                if (height >= 3 || !IsAir(top.Up()) || cane == BlockRegistry::kAir)
                    return false;
                for (; height < 3 && IsAir(top.Up()); ++height) {
                    top = top.Up();
                    blocks.Write(top, cane);
                }
                return true;
            }
            if (kind == Growth::Crop || kind == Growth::Stem) {
                const int age = State(*block, "growth");
                if (age >= 7)
                    return false;
                const bool flower = all.NameIs(*block, "minecraft:torchflower_crop");
                return SetGrowth(at, *block, farm::fertilizedAge(age, int(rng() % 3),
                                 creative && kind == Growth::Crop, flower));
            }
            if (kind != Growth::Berry && kind != Growth::Cocoa)
                return false;
            const bool berry = kind == Growth::Berry;
            const char* key = berry ? "growth" : "age";
            const int age = State(*block, key);
            if (age >= (berry ? 3 : 2))
                return false;
            const auto next = With(*block, key, int32_t(berry && creative ? 3 : age + 1));
            if (next == *block || next == BlockRegistry::kAir)
                return false;
            blocks.Write(at, next);
            return true;
        }
        if (all.NameIs(*block, "minecraft:mangrove_propagule")) {
            if (all.Flag(*block, "hanging"))
                return RipenPropagule(at, *block);
            if (creative || rng() % 100 < 45)
                GrowTree(at, "mangrove");
            return true;
        }
        const auto& name = all.NameOf(*block);
        const size_t start = name.find(':') + 1;
        const auto wood = name.substr(start, name.rfind("_sapling") - start);
        if (NeedsFourSaplings(wood) && !SaplingSquare(at, *block))
            return false;
        if (creative)
            GrowTree(at, wood);
        else if (rng() % 100 < 45) {
            if (all.Flag(*block, "age_bit"))
                GrowTree(at, wood);
            else
                blocks.Write(at, With(*block, "age_bit", true));
        }
        return true;
    }

    bool RandomTicks::RipenPropagule(const BlockPos& at, uint16_t block) {
        const int stage = State(block, "propagule_stage");
        if (stage >= 4)
            return false;
        blocks.Write(at, With(block, "propagule_stage", static_cast<int32_t>(stage + 1)));
        return true;
    }

    void RandomTicks::GrowSapling(const BlockPos& at, uint16_t block) {
        const auto& all = bedrock::Blocks::Get();
        const bool propagule = all.NameIs(block, "minecraft:mangrove_propagule");
        if (propagule && all.Flag(block, "hanging")) {
            RipenPropagule(at, block);
            return;
        }
        if (!Chance(7) || !GrowthLight(at.Up()))
            return;
        if (propagule) {
            GrowTree(at, "mangrove");
            return;
        }
        if (!all.Flag(block, "age_bit")) {
            blocks.Write(at, With(block, "age_bit", true));
            return;
        }
        const std::string& name = all.NameOf(block);
        const size_t start = name.find(':') + 1;
        GrowTree(at, name.substr(start, name.rfind("_sapling") - start));
    }

    void RandomTicks::SpreadGrass(const BlockPos& at, uint16_t block) {
        if (!RulesAt(at.Up()).Is(BlockRules::LightPasses)) {
            if (Chance(4))
                blocks.Write(at, Named("minecraft:dirt"));
            return;
        }
        for (int attempt = 0; attempt < 4; attempt++) {
            const int dx = static_cast<int>(rng() % 3) - 1, dy = static_cast<int>(rng() % 5) - 3,
                      dz = static_cast<int>(rng() % 3) - 1;
            const BlockPos target = at.Offset(dx, dy, dz);
            if (RulesAt(target).Is(BlockRules::Dirt) && RulesAt(target.Up()).Is(BlockRules::LightPasses))
                blocks.Write(target, Named(bedrock::Blocks::Get().NameOf(block)));
        }
    }

    void RandomTicks::GrowColumn(const BlockPos& at, uint16_t block) {
        const auto& all = bedrock::Blocks::Get();
        if (!IsAir(at.Up()))
            return;
        int height = 1;
        for (BlockPos below = at.Down(); height < 3; below = below.Down(), height++)
            if (const auto part = blocks.Read(below); !part || !all.SameKind(*part, block))
                break;
        if (height >= 3)
            return;
        if (const int age = State(block, "age"); age < 15) {
            blocks.Write(at, With(block, "age", static_cast<int32_t>(age + 1)));
            return;
        }
        if (table[block].growth == Growth::Cactus)
            for (int face = 2; face < 6; face++)
                if (!IsAir(at.Up().Beside(face)))
                    return;
        blocks.Write(at.Up(), Named(all.NameOf(block)));
        blocks.Write(at, With(block, "age", static_cast<int32_t>(0)));
    }

    bool RandomTicks::LeafAreaReady(const BlockPos& at, int radius) const {
        const auto* world = dimensions.Loaded(at.dimension);
        if (!world)
            return false;
        for (int x = (at.x - radius) >> 4; x <= (at.x + radius) >> 4; ++x)
            for (int z = (at.z - radius) >> 4; z <= (at.z + radius) >> 4; ++z)
                if (!world->Column(x, z))
                    return false;
        return true;
    }

    void RandomTicks::OnBlockChanged(const BlockChange& change) {
        if (config.generator == "java")
            return;
        const auto& old = table[change.before];
        const auto& now = table[change.after];
        const auto& names = bedrock::Blocks::Get();
        if (!config.Beta() && !names.SameKind(change.before, change.after) &&
            (names.NameIs(change.before, "minecraft:pumpkin") ||
             names.NameIs(change.before, "minecraft:melon_block"))) {
            for (int face = 2; face <= 5; ++face) {
                const auto at = change.at.Beside(face);
                const auto stem = blocks.Read(at);
                if (stem && table[*stem].growth == Growth::Stem &&
                    State(*stem, "facing_direction") == (face ^ 1))
                    blocks.Write(at, With(*stem, "facing_direction", int32_t(0)));
            }
        }
        if (change.placed && now.growth == Growth::Leaves) {
            const auto persistent = With(change.after, "persistent_bit", true);
            blocks.Write(change.at, With(persistent, "update_bit", false), BlockWrite::Clients);
        }
        const bool beta = config.Beta();
        const bool mark = beta ? old.Is(BlockRules::Log) && !now.Is(BlockRules::Log)
                               : old.Is(BlockRules::MarksLeaves);
        const int radius = mark ? 4 : old.growth == Growth::Leaves && (!beta || now.growth != Growth::Leaves) ? 1 : 0;
        if (!radius)
            return;
        const auto& states = bedrock::Blocks::Get();
        if (!beta && (states.SameKind(change.before, change.after) || !LeafAreaReady(change.at, radius + 1)))
            return;
        for (int x = -radius; x <= radius; ++x)
            for (int z = -radius; z <= radius; ++z)
                for (int y = -radius; y <= radius; ++y) {
                    const auto pos = change.at.Offset(x, y, z);
                    const auto id = blocks.Read(pos);
                    if (id && table[*id].growth == Growth::Leaves && !states.Flag(*id, "persistent_bit") &&
                        !states.Flag(*id, "update_bit"))
                        blocks.Write(pos, With(*id, "update_bit", true), BlockWrite::Silent);
                }
    }

    // A leaf must reach a log through adjacent leaves.
    void RandomTicks::DecayLeaves(const BlockPos& at, uint16_t block) {
        if (bedrock::Blocks::Get().Flag(block, "persistent_bit"))
            return;
        if (config.generator != "java") {
            if (!bedrock::Blocks::Get().Flag(block, "update_bit"))
                return;
            const bool legacy = config.Beta();
            if (!legacy && !LeafAreaReady(at, 5)) {
                blocks.Write(at, With(block, "update_bit", false), BlockWrite::Silent);
                return;
            }
            const auto result = beta::CheckLeaf([&](int x, int y, int z) {
                const auto pos = at.Offset(x, y, z);
                if (legacy ? !config.Rules().CanBuild(pos.y)
                           : pos.y < RangeOf(at.dimension).minY || pos.y > RangeOf(at.dimension).MaxY())
                    return beta::SupportCell::Empty;
                const auto id = blocks.Read(pos);
                if (!id)
                    return beta::SupportCell::Unloaded;
                const auto& cell = table[*id];
                if (cell.Is(legacy ? BlockRules::Log : BlockRules::SupportsLeaves))
                    return beta::SupportCell::Wood;
                return cell.growth == Growth::Leaves ? beta::SupportCell::Leaf : beta::SupportCell::Empty;
            });
            if (result == beta::LeafState::Supported)
                blocks.Write(at, With(block, "update_bit", false), BlockWrite::Silent);
            if (result != beta::LeafState::Unsupported)
                return;
            if (rules.Value("dotiledrops"))
                drops.Drop(at, block);
            blocks.Write(at, BlockRegistry::kAir);
            return;
        }
        constexpr int reach = 6;
        std::deque<std::pair<BlockPos, int>> open{{at, 0}};
        std::unordered_set<BlockPos, BlockPosHash> seen{at};
        while (!open.empty() && seen.size() < 1024) {
            const auto [here, steps] = open.front();
            open.pop_front();
            for (int face = 0; face < 6; face++) {
                const BlockPos next = here.Beside(face);
                if (!seen.insert(next).second)
                    continue;
                const BlockRules& there = RulesAt(next);
                if (there.Is(BlockRules::Log) ||
                    !dimensions.Loaded(at.dimension)->Column(next.x >> 4, next.z >> 4))
                    return;
                if (steps + 1 < reach && there.growth == Growth::Leaves)
                    open.push_back({next, steps + 1});
            }
        }
        if (rules.Value("dotiledrops"))
            drops.Drop(at, block);
        blocks.Write(at, BlockRegistry::kAir);
    }

    void RandomTicks::GrowKelp(const BlockPos& at, uint16_t block) {
        // Older worlds hold kelp that grew without water.
        if (blocks.ReadLiquid(at) == BlockRegistry::kAir)
            blocks.WriteLiquid(at, waterlog::Water());
        const int age = State(block, "kelp_age");
        if (age < 25 && Chance(7) && RulesAt(at.Up()).fluid == BlockRules::Fluid::Water)
            GrowInto(at.Up(), With(block, "kelp_age", static_cast<int32_t>(age + 1)));
    }

    void RandomTicks::GrowInto(const BlockPos& at, uint16_t block) {
        const bool wet = RulesAt(at).fluid == BlockRules::Fluid::Water;
        blocks.Write(at, block);
        if (wet && waterlog::Holds(block))
            blocks.WriteLiquid(at, waterlog::Water());
    }

    void RandomTicks::AgeCopper(const BlockPos& at, uint16_t block) {
        if (!Chance(1200))
            return;
        const auto& entry = bedrock::Blocks::Get().Entry(block);
        if (const std::string next = NextCopperStage(entry.name); !next.empty())
            blocks.Write(at, BlockRegistry::Instance().Intern(next, entry.states));
    }

    void RandomTicks::GrowAmethyst(const BlockPos& at) {
        if (!Chance(5))
            return;
        static constexpr const char* kFaceNames[] = {"down", "up", "north", "south", "west", "east"};
        static constexpr std::string_view kStages[] = {
            "minecraft:small_amethyst_bud", "minecraft:medium_amethyst_bud", "minecraft:large_amethyst_bud",
            "minecraft:amethyst_cluster"};
        const size_t face = rng() % 6;
        const BlockPos spot = at.Beside(static_cast<int>(face));
        const auto there = blocks.Read(spot);
        if (!there)
            return;
        size_t stage = 0;
        if (*there != BlockRegistry::kAir && table[*there].fluid != BlockRules::Fluid::Water) {
            const auto grown = std::ranges::find(kStages, bedrock::Blocks::Get().NameOf(*there));
            stage = static_cast<size_t>(grown - std::begin(kStages)) + 1;
        }
        if (stage < std::size(kStages))
            GrowInto(spot, BlockRegistry::Instance().Intern(
                               std::string(kStages[stage]),
                               {{"minecraft:block_face", std::string(kFaceNames[face])}}));
    }

    std::optional<BlockPos> RandomTicks::SaplingSquare(const BlockPos& at, uint16_t sapling) const {
        const auto same = [&](const BlockPos& p) {
            const auto other = blocks.Read(p);
            return other && bedrock::Blocks::Get().SameKind(sapling, *other);
        };
        for (const int dx : {0, -1})
            for (const int dz : {0, -1}) {
                const BlockPos corner = at.Offset(dx, 0, dz);
                if (same(corner) && same(corner.Offset(1, 0, 0)) && same(corner.Offset(0, 0, 1)) &&
                    same(corner.Offset(1, 0, 1)))
                    return corner;
            }
        return std::nullopt;
    }

    bool RandomTicks::GrowTree(const BlockPos& at, std::string wood) {
        if (!config.Beta()) {
            const auto sapling = blocks.Read(at);
            if (!sapling)
                return false;
            const bool joins = NeedsFourSaplings(wood) || wood == "spruce" || wood == "jungle";
            const auto square = joins ? SaplingSquare(at, *sapling) : std::nullopt;
            bedrock::MersenneTwister random(static_cast<uint32_t>(rng()));
            const auto kind = TreeOf(wood, square.has_value(), random);
            if (!kind)
                return false;
            const BlockPos corner = square.value_or(at);
            GrowingTree tree(blocks, at.dimension);
            for (int x = 0; x < (square ? 2 : 1); ++x)
                for (int z = 0; z < (square ? 2 : 1); ++z)
                    tree.Set({corner.x + x, corner.y, corner.z + z}, BlockRegistry::kAir);
            if (!bedrock::GrowTree(*kind, tree, {corner.x, corner.y, corner.z}, random))
                return false;
            tree.Write();
            return true;
        }
        const auto& catalog = BlockCatalog::Instance();
        const DimensionRange range = RangeOf(at.dimension);
        if (!catalog.Knows("minecraft:" + wood + "_log") || !catalog.Knows("minecraft:" + wood + "_leaves"))
            wood = "oak";
        const bool spruce = wood == "spruce";
        const bool tall = spruce || wood == "jungle" || wood == "dark_oak" || wood == "pale_oak";
        const int height = (tall ? 6 : wood == "birch" ? 5 : 4) + static_cast<int>(rng() % 3);
        if (at.y + height + 2 > range.MaxY())
            return false;
        for (int dy = 1; dy <= height; dy++)
            if (!RulesAt(at.Up(dy)).Is(BlockRules::TreeRoom))
                return false;
        const BlockRules ground = RulesAt(at.Down());
        if (!ground.Is(BlockRules::TreeGround))
            return false;

        const uint16_t log = BlockRegistry::Instance().Intern("minecraft:" + wood + "_log",
                                                              {{"pillar_axis", std::string("y")}});
        const uint16_t leaves = BlockRegistry::Instance().Intern(
            "minecraft:" + wood + "_leaves", {{"persistent_bit", false}, {"update_bit", false}});
        const auto leaf = [&](int dx, int dy, int dz) {
            if (const BlockPos spot = at.Offset(dx, dy, dz); IsAir(spot))
                blocks.Write(spot, leaves);
        };
        if (spruce) {
            int r = 0;
            for (int dy = height + 1; dy >= 2; dy--) {
                for (int dx = -r; dx <= r; dx++)
                    for (int dz = -r; dz <= r; dz++)
                        if (std::abs(dx) + std::abs(dz) <= r + 1 &&
                            !(std::abs(dx) == r && std::abs(dz) == r && r > 0))
                            leaf(dx, dy, dz);
                r = r >= 2 ? 1 : r + 1;
            }
        } else {
            for (int dy = height - 3; dy <= height + 1; dy++) {
                const int r = dy <= height - 2 ? 2 : 1;
                for (int dx = -r; dx <= r; dx++)
                    for (int dz = -r; dz <= r; dz++) {
                        const bool corner = std::abs(dx) == r && std::abs(dz) == r;
                        if (!corner || (dy != height + 1 && rng() % 2 != 0))
                            leaf(dx, dy, dz);
                    }
            }
        }
        for (int dy = 0; dy < height; dy++)
            blocks.Write(at.Up(dy), log);
        if (ground.Is(BlockRules::TurnsToDirt))
            blocks.Write(at.Down(), Named("minecraft:dirt"));
        return true;
    }
}
