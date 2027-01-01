#include "world/actor/projectile/Fishing.hpp"

#include "network/session/Session.hpp"
#include "world/actor/access/Level.hpp"
#include "world/actor/access/Random.hpp"
#include "world/actor/access/Roster.hpp"
#include "world/actor/component/Components.hpp"
#include "world/actor/mob/MobItems.hpp"
#include "world/actor/projectile/Flight.hpp"
#include "world/actor/spawn/Spawner.hpp"
#include "world/inventory/Durability.hpp"
#include "world/inventory/Inventory.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Waterlog.hpp"
#include "world/level/chunk/Chunk.hpp"
#include "world/level/levelgen/bedrock/Biomes.hpp"
#include "world/loot/BedrockLoot.hpp"
#include "world/loot/Loot.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::server::actor {
    namespace fishing {
        namespace {
            constexpr int kLuckOfTheSea = 23, kLure = 24;

            bool isRod(const ItemStack& stack) {
                const auto* item =
                    stack.Empty() ? nullptr : BlockCatalog::Instance().ItemById(stack.networkId);
                return item && item->name == "minecraft:fishing_rod";
            }

            bool jungle(const Level& level, const Block& at) {
                const auto* column = level.blocks().Column(at.x >> 4, at.z >> 4);
                if (!column) {
                    return false;
                }
                const int biome = bedrock::BiomeById(column->BlockNetBiome(at.x & 15, at.y, at.z & 15));
                return biome >= 0 && std::string_view(bedrock::kBiomeTable[biome].name).contains("jungle");
            }

            std::vector<ItemStack> pluginCatch(const std::string& table, Random& random) {
                LootContext context;
                context.rng = &random.engine;
                std::vector<ItemStack> out;
                for (const auto& drop : LootTables::Instance().Roll(table, context)) {
                    const std::string item = LootTables::BedrockItemName(drop.item);
                    for (int left = std::clamp(drop.count, 0, 4096); left > 0;) {
                        const auto stack = stackOf(item, left);
                        if (stack.Empty()) {
                            break;
                        }
                        const int most = std::max(1, MaxStack(stack.networkId));
                        out.push_back(stackOf(item, std::min(left, most)));
                        left -= out.back().count;
                    }
                }
                return out;
            }

            void enchant(ItemStack& stack, std::string_view item, Random& random) {
                constexpr int16_t kUnbreaking = 17, kPower = 19;
                if (item == "minecraft:bow") {
                    const int power = random.pick(1, 4);
                    stack.enchants = {{kPower, power}, {kUnbreaking, random.pick(1, 3)}};
                } else if (item == "minecraft:fishing_rod") {
                    const int luck = random.pick(1, 3);
                    stack.enchants = {{kLuckOfTheSea, luck}, {kUnbreaking, random.pick(1, 3)}};
                } else {
                    stack.enchants = {{kUnbreaking, random.pick(1, 3)}};
                }
                if (const int durability = MaxDurability(stack.networkId); durability > 1) {
                    stack.damage = static_cast<uint16_t>(random.pick(durability / 2, durability - 1));
                }
            }

            // Native weighted categories; luck shifts junk into treasure.
            std::vector<ItemStack> usualCatch(const Level& level, const Block& at, int luck, Random& random) {
                static constexpr const char* kTreasure[] = {
                    "minecraft:name_tag", "minecraft:saddle",      "minecraft:nautilus_shell",
                    "minecraft:bow",      "minecraft:fishing_rod", "minecraft:enchanted_book"};
                static constexpr const char* kJunk[] = {
                    "minecraft:leather",      "minecraft:leather_boots", "minecraft:stick",
                    "minecraft:string",       "minecraft:bowl",          "minecraft:bone",
                    "minecraft:rotten_flesh", "minecraft:ink_sac",       "minecraft:tripwire_hook"};
                const int category = random.pick(1, 100);
                std::string item;
                bool enchanted = false;
                if (category <= 5 + 2 * luck) {
                    const int pick = random.pick(0, 5);
                    item = kTreasure[pick];
                    enchanted = pick >= 3;
                } else if (category <= 15 + luck) {
                    item = kJunk[random.pick(0, 8)];
                    if (jungle(level, at) && random.pick(0, 3) == 0) {
                        item = "minecraft:bamboo";
                    }
                } else {
                    const int pick = random.pick(1, 100);
                    item = pick <= 60   ? "minecraft:cod"
                           : pick <= 85 ? "minecraft:salmon"
                           : pick <= 87 ? "minecraft:tropical_fish"
                                        : "minecraft:pufferfish";
                }
                ItemStack stack = stackOf(item, 1);
                if (stack.Empty()) {
                    return {};
                }
                if (enchanted) {
                    enchant(stack, item, random);
                }
                return {stack};
            }

            std::vector<ItemStack> catchFish(const Level& level, const Block& at, const ItemStack& rod,
                                             Random& random) {
                bedrockloot::Context context;
                context.luck = std::clamp(rod.Enchant(kLuckOfTheSea), 0, 3);
                context.difficulty = level.difficulty();
                const std::string table = jungle(level, at) ? "gameplay/jungle_fishing" : "gameplay/fishing";
                if (bedrockloot::LegacyOverride(table)) {
                    return pluginCatch(table, random);
                }
                if (const auto loot = bedrockloot::Roll(table, context, random.engine)) {
                    return *loot;
                }
                return usualCatch(level, at, context.luck, random);
            }

            entt::entity hookOf(const entt::registry& world, uint64_t player) {
                for (const auto [actor, hook, shooter] :
                     world.view<const FishingHook, const Shooter>().each()) {
                    if (shooter.id == player) {
                        return actor;
                    }
                }
                return entt::null;
            }

            // Pulls the hook in with what hangs on it. Returns how much that wears the rod.
            int reelIn(entt::registry& world, entt::entity actor, Session& player, const ItemStack& rod,
                       Random& random) {
                const auto& level = world.ctx().get<Level>();
                const FishingHook hook = world.get<FishingHook>(actor);
                const Position at = world.get<Position>(actor);
                if (hook.hooked) {
                    const auto mob = world.ctx().get<Roster>().find(hook.hooked);
                    if (mob == entt::null || !world.all_of<Creature>(mob) || world.all_of<Dying>(mob)) {
                        return 0;
                    }
                    const auto& there = world.get<Position>(mob);
                    auto& velocity = world.get<Velocity>(mob);
                    velocity.x += (player.X() - there.x) * 0.1;
                    velocity.y += (player.Y() - there.y) * 0.1;
                    velocity.z += (player.Z() - there.z) * 0.1;
                    world.emplace_or_replace<Pushed>(mob);
                    return 5;
                }
                const auto block = blockAt(at.x, at.y, at.z);
                if (world.all_of<InWater>(actor) && hook.biteTicks > 0 && water(level, block)) {
                    const auto loot = catchFish(level, block, rod, random);
                    for (const auto& stack : loot) {
                        level.dropItem(stack, at.x, at.y + 0.15, at.z, (player.X() - at.x) * 0.1,
                                       (player.Y() - at.y) * 0.1 + 0.15, (player.Z() - at.z) * 0.1, 0, true);
                    }
                    if (loot.empty()) {
                        return 0;
                    }
                    Spawner(world).experience(player.X(), player.Y() - 1.4, player.Z(), random.pick(1, 6));
                    return 1;
                }
                return world.all_of<Stuck>(actor) ? 2 : 0;
            }
        }

        const ItemStack* activeRod(Session& player, const FishingHook& hook) {
            auto& inventory = player.Inventory();
            const auto& stack = hook.offhand ? inventory.offhand : inventory.MainHeld();
            return isRod(stack) ? &stack : nullptr;
        }

        bool withinLine(const Position& hook, const Session& player) {
            const double x = hook.x - player.X(), y = hook.y - player.Y(), z = hook.z - player.Z();
            return x * x + y * y + z * z <= 32 * 32;
        }

        bool reachesWorld(const Level& level, const Block& at) {
            const auto range = RangeOf(level.dimension);
            return at.y >= range.minY && at.y <= range.MaxY() && level.loaded(at.x, at.z);
        }

        bool reachesWorld(const Level& level, const Position& at) {
            return reachesWorld(level, blockAt(at.x, at.y, at.z));
        }

        bool water(const Level& level, const Block& at) {
            return waterlog::IsWater(level.block(at)) ||
                   waterlog::IsWater(level.blocks().GetLiquid(at.x, at.y, at.z));
        }

        void wait(FishingHook& hook, const ItemStack& rod, Random& random) {
            hook.waitTicks = std::max(20, random.pick(100, 600) - 100 * std::clamp(rod.Enchant(kLure), 0, 3));
            hook.biteTicks = 0;
        }

        bool useRod(entt::registry& world, Session& player) {
            const ItemStack rod = player.Inventory().Held();
            if (!isRod(rod)) {
                return false;
            }
            if (!player.InGame() || player.Dead() || player.Spectator() || player.Visitor() ||
                !std::isfinite(player.Yaw()) || !std::isfinite(player.Pitch())) {
                return true;
            }
            const Spawner spawner(world);
            const bool offhand = player.Inventory().offActive;
            if (const auto actor = hookOf(world, player.Id()); actor != entt::null) {
                // A click on a block also comes as a click in the air.
                if (world.get<Age>(actor).ticks < 3 || world.get<FishingHook>(actor).offhand != offhand) {
                    return true;
                }
                const auto& level = world.ctx().get<Level>();
                const Position at = world.get<Position>(actor);
                const bool reachable = withinLine(at, player) && reachesWorld(level, at);
                static thread_local Random random{std::mt19937{std::random_device{}()}};
                const int wear = reachable ? reelIn(world, actor, player, rod, random) : 0;
                spawner.remove(actor);
                if (wear) {
                    player.DamageHeld(wear);
                }
                return true;
            }
            const double yaw = player.Yaw() * std::numbers::pi / 180.0,
                         pitch = player.Pitch() * std::numbers::pi / 180.0;
            const double x = -std::sin(yaw) * std::cos(pitch), y = -std::sin(pitch),
                         z = std::cos(yaw) * std::cos(pitch);
            const auto hook = spawner.projectile(ProjectileType::FishingHook, player.X() + x * 0.3,
                                                 player.Y() - 0.1 + y * 0.3, player.Z() + z * 0.3, x * 1.25,
                                                 y * 1.25, z * 1.25, player.Id());
            if (hook) {
                hook.get<FishingHook>().offhand = offhand;
                hook.remove<Persistent>();
                for (Session* listener : world.ctx().get<Level>().players()) {
                    listener->PlaySound("Throw", player.X(), player.Y(), player.Z(), -1,
                                        "minecraft:fishing_hook");
                }
            }
            return true;
        }
    }
}
