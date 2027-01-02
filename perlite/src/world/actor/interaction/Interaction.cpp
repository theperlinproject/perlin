#include "world/actor/interaction/Boats.hpp"
#include "world/actor/interaction/Interaction.hpp"

#include "network/session/Session.hpp"
#include "world/actor/access/Level.hpp"
#include "world/actor/access/Outbox.hpp"
#include "world/actor/access/Random.hpp"
#include "world/actor/access/Roster.hpp"
#include "world/actor/component/Components.hpp"
#include "world/actor/mob/AnimalRules.hpp"
#include "world/actor/mob/MobItems.hpp"
#include "world/actor/mob/VanillaEntities.hpp"
#include "world/actor/mob/WoolColors.hpp"
#include "world/actor/spawn/Spawner.hpp"
#include "world/inventory/Inventory.hpp"
#include "world/level/block/BlockCatalog.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace perlin::server::actor {
    namespace {
        // One use of an item on one mob.
        struct Use {
            entt::registry& world;
            Session& by;
            entt::handle mob;
            ItemStack held;
            std::string item;
            const Level& level;

            const Position& at() const {
                return mob.get<Position>();
            }
            bool creative() const {
                return by.GameMode() == 1;
            }
            void spendItem() const {
                if (!creative()) {
                    by.Inventory().TakeHeld(1);
                }
                by.SendInventory();
            }
            void wearTool() const {
                by.DamageHeld(1);
                by.SendInventory();
            }
            void event(int event) const {
                world.ctx().get<Outbox>().events.push_back({mob.get<ActorId>().value, event});
            }
            void drop(const std::string& name, int count) const {
                if (const auto stack = stackOf(name, count); !stack.Empty()) {
                    level.dropItem(stack, at().x, at().y + 0.5, at().z, 0, 0.15, 0);
                }
            }
            void keep() const {
                mob.emplace_or_replace<Persistent>();
            }
            // Sits or stands still where it is.
            void settle() const {
                mob.remove<Goal, GroundPath>();
                auto& velocity = mob.get<Velocity>();
                velocity.x = velocity.z = 0;
            }
        };

        // Turns one item of the hand into another. False when there is no such item.
        bool fill(const Use& use, const std::string& result, bool milking = true) {
            const auto stack = stackOf(result, 1);
            if (stack.Empty()) {
                return false;
            }
            auto& inventory = use.by.Inventory();
            if (use.creative()) {
                // Creative keeps the source item and receives at most one of the result.
                if (std::ranges::none_of(inventory.main, [&](const ItemStack& slot) {
                        return !slot.Empty() && slot.networkId == stack.networkId;
                    })) {
                    inventory.Give(stack.networkId, 1);
                }
            } else {
                inventory.TakeHeld(1);
                if (inventory.Held().Empty()) {
                    inventory.HeldRef() = inventory.MakeStack(stack.networkId, 1);
                } else if (inventory.Give(stack.networkId, 1)) {
                    use.drop(result, 1);
                }
            }
            use.by.SendInventory();
            if (milking)
                use.level.sound("Milk", use.at().x, use.at().y, use.at().z);
            return true;
        }

        bool giveName(const Use& use) {
            if (use.item != "minecraft:name_tag" || use.held.name.empty() || use.held.name.size() > 256) {
                return false;
            }
            use.mob.emplace_or_replace<CustomName>(use.held.name);
            use.keep();
            use.spendItem();
            return true;
        }

        bool milk(const Use& use) {
            if (use.mob.all_of<Baby>()) {
                return false;
            }
            if (use.mob.all_of<Milkable>() && use.item == "minecraft:bucket" && use.held.meta == 0) {
                return fill(use, "minecraft:milk_bucket");
            }
            return use.mob.all_of<Mooshroom>() && use.item == "minecraft:bowl" &&
                   fill(use, "minecraft:mushroom_stew");
        }

        // A shorn mooshroom is a cow, and leaves five mushrooms of its colour.
        bool shearMushrooms(const Use& use) {
            const auto cow = Spawner(use.world).mob("minecraft:cow", use.at().x, use.at().y, use.at().z);
            if (!cow) {
                return false;
            }
            const auto& mooshroom = use.mob;
            const auto& rotation = mooshroom.get<Rotation>();
            cow.get<Rotation>() = {rotation.yaw, rotation.headYaw, 0};
            auto& health = cow.get<Health>();
            health.current = std::min(mooshroom.get<Health>().current, health.max);
            if (const auto* name = mooshroom.try_get<CustomName>()) {
                cow.emplace<CustomName>(*name);
            }
            if (const auto* cooldown = mooshroom.try_get<BreedCooldown>()) {
                cow.emplace<BreedCooldown>(*cooldown);
            }
            const auto* variant = mooshroom.try_get<Variant>();
            use.wearTool();
            use.drop(variant && variant->value == 1 ? "minecraft:brown_mushroom" : "minecraft:red_mushroom",
                     5);
            use.level.sound("Shear", use.at().x, use.at().y, use.at().z);
            Spawner(use.world).remove(mooshroom);
            return true;
        }

        bool shear(const Use& use) {
            if (use.item != "minecraft:shears" || use.mob.all_of<Baby>()) {
                return false;
            }
            if (use.mob.all_of<Mooshroom>()) {
                return shearMushrooms(use);
            }
            if (!use.mob.all_of<Woolly>() || use.mob.all_of<Sheared>()) {
                return false;
            }
            use.mob.emplace<Sheared>();
            use.keep();
            use.wearTool();
            const auto* color = use.mob.try_get<Color>();
            use.drop(woolOf(color ? color->value : 0), 1 + use.world.ctx().get<Random>().below(3));
            use.level.sound("Shear", use.at().x, use.at().y, use.at().z);
            return true;
        }

        bool owns(const Use& use) {
            const auto* tamed = use.mob.try_get<Tamed>();
            return tamed && tamed->account == use.by.StorageId();
        }

        // Dyes a sheep's wool or the collar of one's own pet.
        bool dye(const Use& use) {
            const auto color = dyeColor(use.item);
            const bool wool = use.mob.all_of<Woolly>() && !use.mob.all_of<Sheared>();
            const auto* current = use.mob.try_get<Color>();
            if (!color || !(wool || (owns(use) && use.mob.all_of<Breeds>())) || (current && current->value == *color)) {
                return false;
            }
            use.mob.emplace_or_replace<Color>(*color);
            use.keep();
            use.spendItem();
            return true;
        }

        // A golden dandelion keeps a baby young, and another one lets it grow again.
        bool pauseGrowth(const Use& use) {
            constexpr int kCooldownTicks = 40;
            if (use.item != "minecraft:golden_dandelion" || !use.mob.all_of<Baby, Grows>() ||
                use.mob.all_of<GrowthItemCooldown>()) {
                return false;
            }
            const auto* rules = animalRules(*use.mob.get<Definition>().def);
            if (!rules) {
                const auto* vanilla = VanillaEntities::Instance().Get(use.mob.get<Definition>().def->id);
                rules = vanilla ? &vanilla->animal : nullptr;
            }
            if (!rules || !rules->goldenDandelion) {
                return false;
            }
            const bool pauses = !use.mob.all_of<GrowthPaused>();
            if (pauses) {
                use.mob.emplace<GrowthPaused>();
            } else {
                use.mob.remove<GrowthPaused>();
            }
            use.mob.get<Baby>().growTicks = use.mob.get<Grows>().ticks;
            use.mob.emplace<GrowthItemCooldown>(kCooldownTicks);
            use.keep();
            use.spendItem();
            for (Session* player : use.level.players()) {
                player->PlaySoundTo(pauses ? "mob.pause_growth" : "mob.reset_growth", use.at().x, use.at().y,
                                    use.at().z, 1, 1);
            }
            return true;
        }

        bool consumeFood(const Use& use) {
            if (use.item == "minecraft:tropical_fish_bucket")
                return use.creative() || fill(use, "minecraft:water_bucket", false);
            use.spendItem();
            return true;
        }

        bool eats(const std::vector<std::string>& foods, const std::string& item) {
            return std::ranges::find(foods, item) != foods.end();
        }

        float foodValue(const std::vector<VanillaAnimal::Food>& foods, const std::string& item) {
            const auto food = std::ranges::find(foods, item, &VanillaAnimal::Food::item);
            return food == foods.end() ? 0.0f : food->amount;
        }

        bool tame(const Use& use, const VanillaAnimal& rules) {
            constexpr int kFails = 6, kSucceeds = 7, kRedCollar = 14;
            const auto* target = use.mob.try_get<Target>();
            if (use.mob.all_of<Tamed>() || (target && target->provoked) || !eats(rules.tame, use.item)) {
                return false;
            }
            use.spendItem();
            auto& random = use.world.ctx().get<Random>();
            if (std::uniform_real_distribution<float>(0, 1)(random.engine) >= rules.tameChance) {
                use.event(kFails);
                return true;
            }
            use.mob.emplace<Tamed>(use.by.StorageId(), use.by.Id());
            if (use.mob.all_of<Breeds>())
                use.mob.emplace_or_replace<Color>(kRedCollar);
            use.mob.emplace_or_replace<Sitting>();
            use.mob.remove<Target>();
            use.keep();
            use.settle();
            if (rules.tameHealth > 0) {
                use.mob.get<Health>() = {rules.tameHealth, rules.tameHealth};
            }
            use.mob.emplace_or_replace<HealthChanged>();
            use.event(kSucceeds);
            return true;
        }

        bool feedBaby(const Use& use, const VanillaAnimal& rules) {
            constexpr int kGrows = 60;
            auto* baby = use.mob.try_get<Baby>();
            const float growth = foodValue(rules.feed, use.item);
            if (!baby || growth <= 0 || use.mob.all_of<GrowthPaused>() ||
                (rules.requireTame && !use.mob.all_of<Tamed>())) {
                return false;
            }
            if (!consumeFood(use))
                return false;
            if (baby->growTicks < 0) {
                baby->growTicks = rules.growTicks;
            }
            baby->growTicks =
                std::max(0, baby->growTicks -
                                std::max(1, static_cast<int>(static_cast<float>(baby->growTicks) * growth)));
            use.keep();
            use.event(kGrows);
            return true;
        }

        bool heal(const Use& use, const VanillaAnimal& rules) {
            constexpr int kEats = 57;
            auto& health = use.mob.get<Health>();
            const float points = foodValue(rules.heal, use.item);
            if (!use.mob.all_of<Tamed>() || use.mob.all_of<Baby, GrowthPaused>() ||
                health.current >= health.max || points <= 0) {
                return false;
            }
            health.current = std::min(health.max, health.current + points);
            use.spendItem();
            use.event(kEats);
            use.mob.emplace_or_replace<HealthChanged>();
            return true;
        }

        bool startLove(const Use& use, const VanillaAnimal& rules) {
            constexpr int kHearts = 21;
            const auto& health = use.mob.get<Health>();
            if (use.mob.any_of<Baby, InLove, BreedCooldown>() ||
                (rules.requireTame && !use.mob.all_of<Tamed>()) ||
                (rules.requireFullHealth && health.current < health.max) ||
                (use.mob.all_of<Sitting>() && !rules.allowSitting) || !eats(rules.breed, use.item)) {
                return false;
            }
            if (!consumeFood(use))
                return false;
            use.mob.emplace<InLove>(rules.loveTicks);
            use.mob.remove<Courting>();
            use.keep();
            use.event(kHearts);
            return true;
        }

        // An empty hand tells one's own pet to sit down or to get up.
        bool toggleSitting(const Use& use) {
            if (!owns(use) || !use.held.Empty()) {
                return false;
            }
            if (!use.mob.remove<Sitting>()) {
                use.mob.emplace<Sitting>();
            }
            use.settle();
            return true;
        }
    }

    bool interact(entt::registry& world, Session& by, uint64_t id) {
        const auto& level = world.ctx().get<Level>();
        const entt::handle mob(world, world.ctx().get<Roster>().find(id));
        if (!mob || !mob.any_of<Creature, Boat>() || mob.any_of<Dying, Dragon>() || !by.InGame() || by.Dead() ||
            by.Visitor() || by.Spectator() || by.DimensionId() != level.dimension) {
            return false;
        }
        const auto& at = mob.get<Position>();
        const double dx = at.x - by.X(), dy = at.y - (by.Y() - kEyeHeight), dz = at.z - by.Z();
        if (dx * dx + dy * dy + dz * dz > 36 || !level.loaded(at.x, at.z)) {
            return false;
        }
        if (mob.all_of<Boat>()) {
            if (by.Sneaking() || mob.get<Boat>().driver)
                return false;
            // Bedrock lets a rider move straight from one boat into another.
            for (auto e : world.view<Boat>())
                if (e != mob.entity() && world.get<Boat>(e).driver == by.Id())
                    setDriver(world, e, 0);
            setDriver(world, mob.entity(), by.Id());
            return true;
        }
        const ItemStack held = by.Inventory().Held();
        const auto* item = held.Empty() ? nullptr : BlockCatalog::Instance().ItemById(held.networkId);
        const Use use{world, by, mob, held, item ? item->name : std::string(), level};
        if (giveName(use) || milk(use) || shear(use) || dye(use) || pauseGrowth(use)) {
            return true;
        }
        const auto* rules = animalRules(*mob.get<Definition>().def);
        return rules && (tame(use, *rules) || feedBaby(use, *rules) || heal(use, *rules) ||
                         startLove(use, *rules) || toggleSitting(use));
    }
}
