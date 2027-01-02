#include "world/actor/storage/ActorStorage.hpp"

#include "world/actor/access/Level.hpp"
#include "world/actor/access/Roster.hpp"
#include "world/actor/component/Components.hpp"
#include "world/actor/component/Boat.hpp"
#include "world/actor/mob/MobComponents.hpp"
#include "world/actor/mob/MobDef.hpp"
#include "world/actor/mob/MobRegistry.hpp"
#include "world/actor/projectile/Flight.hpp"
#include "world/actor/projectile/ProjectileKinds.hpp"
#include "world/actor/spawn/Spawner.hpp"
#include "world/actor/storage/TridentStorage.hpp"
#include "world/inventory/ItemNbt.hpp"
#include "world/level/block/BlockCatalog.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <optional>
#include <string>

namespace perlin::server::actor {
    namespace {
        constexpr int kLongTime = 1728000;

        bool saves(const entt::const_handle& actor) {
            if (actor.all_of<Boat>())
                return true;
            return actor.all_of<Creature, Persistent>() && !actor.any_of<Dragon, Dying>() &&
                   actor.get<Health>().current > 0 && !actor.get<Definition>().def->wireId;
        }

        nbt::Value real(double number) {
            auto value = nbt::Value::Make(nbt::Double);
            value.real = number;
            return value;
        }

        // The number of a component that may be missing.
        template <class Component, class Value>
        auto valueOr(const entt::const_handle& mob, Value Component::* field, Value missing) {
            const auto* component = mob.try_get<Component>();
            return component ? component->*field : missing;
        }

        nbt::Value saveMob(const entt::const_handle& mob) {
            auto value = nbt::Value::Make(nbt::Compound);
            const auto& position = mob.get<Position>();
            const auto& health = mob.get<Health>();
            value.SetLong("UniqueId", static_cast<int64_t>(mob.get<ActorId>().value));
            value.SetString("identifier", mob.get<Definition>().def->id);
            if (const auto* boat = mob.try_get<Boat>()) {
                value.SetString("BoatItem", boat->item);
                if (std::ranges::any_of(boat->slots, [](const ItemStack& item) { return !item.Empty(); }))
                    value.Set("BoatSlots", ItemListToNbt(boat->slots));
            }
            value.Set("X", real(position.x));
            value.Set("Y", real(position.y));
            value.Set("Z", real(position.z));
            value.SetFloat("Yaw", mob.get<Rotation>().yaw);
            value.SetFloat("Health", health.current);
            value.SetFloat("MaxHealth", health.max);
            value.SetFloat("Damage", valueOr(mob, &AttackDamage::amount, -1.0f));
            value.SetByte("Baby", mob.all_of<Baby>());
            value.SetByte("Sheared", mob.all_of<Sheared>());
            value.SetByte("GrowthPaused", mob.all_of<GrowthPaused>());
            value.SetByte("Sitting", mob.all_of<Sitting>());
            value.SetInt("GrowTicks", valueOr(mob, &Baby::growTicks, -1));
            value.SetInt("LoveTicks", valueOr(mob, &InLove::ticks, 0));
            value.SetInt("BreedCooldown", valueOr(mob, &BreedCooldown::ticks, 0));
            value.SetInt("EggTicks", valueOr(mob, &LaysEggs::ticks, -1));
            value.SetInt("GrowthItemCooldown", valueOr(mob, &GrowthItemCooldown::ticks, 0));
            value.SetInt("Color", valueOr(mob, &Color::value, -1));
            value.SetInt("Variant", valueOr(mob, &Variant::value, -1));
            value.SetInt("Size", valueOr(mob, &SizeClass::index, -1));
            value.SetString("Owner", valueOr(mob, &Tamed::account, std::string()));
            value.SetString("CustomName", valueOr(mob, &CustomName::text, std::string()));
            if (const auto* held = mob.try_get<HeldItem>()) {
                if (const auto* item = BlockCatalog::Instance().ItemById(held->networkId)) {
                    value.SetString("Held", item->name);
                }
            }
            return value;
        }

        // Reads the numbers of a mob and keeps each within its range.
        class Reader {
        public:
            explicit Reader(const nbt::Value& value) : value(value) {}

            float number(const char* field, float missing, float lowest, float highest) const {
                const double number = value.Real(field, missing);
                return std::isfinite(number)
                           ? static_cast<float>(std::clamp(number, static_cast<double>(lowest),
                                                           static_cast<double>(highest)))
                           : missing;
            }
            int whole(const char* field, int missing, int lowest, int highest) const {
                const double number = value.Real(field, missing);
                return std::isfinite(number)
                           ? static_cast<int>(std::clamp(number, static_cast<double>(lowest),
                                                         static_cast<double>(highest)))
                           : missing;
            }
            bool flag(const char* field) const {
                return value.Real(field) != 0;
            }

        private:
            const nbt::Value& value;
        };

        template <class Component> void giveIf(const entt::handle& mob, bool has) {
            if (has) {
                mob.emplace_or_replace<Component>();
            }
        }
        template <class Component> void giveTicks(const entt::handle& mob, int ticks) {
            if (ticks > 0) {
                mob.emplace_or_replace<Component>(ticks);
            }
        }

        void readMob(const entt::handle& mob, const MobType& type, const nbt::Value& saved) {
            const Reader read(saved);
            const MobDef& def = type.def;
            auto& rotation = mob.get<Rotation>();
            rotation.yaw = rotation.headYaw = read.number("Yaw", 0, -360, 360);
            auto& health = mob.get<Health>();
            health.max = read.number("MaxHealth", def.health, 0.1f, 100000);
            health.current = read.number("Health", def.health, 0.01f, health.max);
            if (const float damage = read.number("Damage", -1, -1, 100000); damage >= 0) {
                mob.emplace<AttackDamage>(damage);
            }
            if (read.flag("Baby")) {
                mob.emplace<Baby>(read.whole("GrowTicks", -1, -1, kLongTime));
            }
            giveIf<Sheared>(mob, read.flag("Sheared"));
            giveIf<GrowthPaused>(mob, read.flag("GrowthPaused"));
            giveIf<Sitting>(mob, read.flag("Sitting"));
            giveTicks<InLove>(mob, read.whole("LoveTicks", 0, 0, kLongTime));
            giveTicks<BreedCooldown>(mob, read.whole("BreedCooldown", 0, 0, kLongTime));
            giveTicks<GrowthItemCooldown>(mob, read.whole("GrowthItemCooldown", 0, 0, 40));
            if (auto* eggs = mob.try_get<LaysEggs>()) {
                eggs->ticks = read.whole("EggTicks", -1, -1, kLongTime);
            }
            if (const int color = read.whole("Color", -1, -1, 15); color >= 0) {
                mob.emplace<Color>(color);
            }
            if (const int variant = read.whole("Variant", -1, -1, INT_MAX); variant >= 0) {
                mob.emplace<Variant>(variant);
            }
            const int size = read.whole("Size", -1, -1, 1024);
            if (size >= 0 && size < static_cast<int>(type.sizes.size())) {
                const auto& box = type.sizes[static_cast<size_t>(size)];
                mob.emplace<SizeClass>(size, box.width, box.height);
            }
            if (const auto owner = saved.String("Owner"); !owner.empty()) {
                mob.emplace<Tamed>(owner);
            }
            if (const auto name = saved.String("CustomName"); !name.empty()) {
                mob.emplace<CustomName>(name);
            }
            if (const auto* item = BlockCatalog::Instance().ItemByName(saved.String("Held"))) {
                mob.emplace<HeldItem>(item->networkId);
            }
        }

        class Loader {
        public:
            explicit Loader(entt::registry& world)
                : world(world), firstId(firstActorId(world.ctx().get<Level>().dimension)) {}

            bool mob(const nbt::Value& saved) const {
                const std::string type = saved.String("identifier");
                const auto* known = MobRegistry::Instance().Find(type);
                const Position position{saved.Real("X", NAN), saved.Real("Y", NAN), saved.Real("Z", NAN)};
                const auto id = freeId(saved);
                if (id && insideWorld(position) && (type == "minecraft:boat" || type == "minecraft:chest_boat")) {
                    const Reader read(saved);
                    const auto boat = Spawner(world).boat(saved.String("BoatItem"), position,
                                              read.number("Yaw", 0, -360, 360), *id);
                    if (!boat)
                        return false;
                    if (const auto* slots = saved.Find("BoatSlots"); slots && slots->type == nbt::List) {
                        ItemListFromNbt(slots, nullptr, boat.get<Boat>().slots);
                    }
                    return true;
                }
                if (!known || type == "minecraft:ender_dragon" || !id || !insideWorld(position) ||
                    saved.String("Owner").size() > 256 || saved.String("CustomName").size() > 256) {
                    return false;
                }
                const auto mob = Spawner(world).restore(*id, known->def, position);
                describeMob(mob, *known);
                readMob(mob, *known, saved);
                return true;
            }

            bool trident(const nbt::Value& saved) const {
                const auto id = freeId(saved);
                const auto record = readTrident(saved);
                if (!id || !record) {
                    return false;
                }
                const auto trident =
                    Spawner(world).restore(*id, projectileDef(ProjectileType::Trident), record->position);
                describeProjectile(trident, ProjectileType::Trident);
                restoreTrident(trident, *record);
                return true;
            }

        private:
            // The id of the save, when it belongs to this dimension and no other actor has it.
            std::optional<uint64_t> freeId(const nbt::Value& saved) const {
                const auto* value = saved.Find("UniqueId");
                if (!value || value->type != nbt::Long || value->integer < 0) {
                    return std::nullopt;
                }
                const auto id = static_cast<uint64_t>(value->integer);
                if (id < firstId || id >= firstId + kActorIdsPerDimension - 1 ||
                    world.ctx().get<Roster>().find(id) != entt::null) {
                    return std::nullopt;
                }
                return id;
            }

            entt::registry& world;
            uint64_t firstId;
        };

        bool isList(const nbt::Value* value) {
            return value && value->type == nbt::List && value->listType == nbt::Compound;
        }

        bool loadAll(entt::registry& world, const nbt::Value& saved) {
            const Loader load(world);
            const auto* mobs = saved.Find("Actors");
            const auto* tridents = saved.Find("ThrownTridents");
            if (!isList(mobs) || (tridents && !isList(tridents))) {
                return false;
            }
            return std::ranges::all_of(mobs->list,
                                       [&](const nbt::Value& mob) {
                                           return load.mob(mob);
                                       }) &&
                   (!tridents || std::ranges::all_of(tridents->list, [&](const nbt::Value& trident) {
                       return load.trident(trident);
                   }));
        }
    }

    bool insideWorld(const Position& position) {
        return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) &&
               std::abs(position.x) <= 30000000 && std::abs(position.z) <= 30000000 &&
               std::abs(position.y) <= 4096;
    }

    nbt::Value saveActors(const entt::registry& world) {
        auto mobs = nbt::Value::Make(nbt::List), tridents = nbt::Value::Make(nbt::List);
        mobs.listType = tridents.listType = nbt::Compound;
        eachOf(world, world.ctx().get<Roster>().actors, [&](entt::entity entity) {
            const entt::const_handle actor(world, entity);
            if (!insideWorld(actor.get<Position>())) {
                return;
            }
            if (saves(actor)) {
                mobs.list.push_back(saveMob(actor));
            } else if (savesTrident(actor)) {
                tridents.list.push_back(saveTrident(actor));
            }
        });
        auto root = nbt::Value::Make(nbt::Compound);
        root.SetInt("Version", 1);
        root.Set("Actors", std::move(mobs));
        if (!tridents.list.empty()) {
            root.Set("ThrownTridents", std::move(tridents));
        }
        return root;
    }

    bool loadActors(entt::registry& world, const nbt::Value& saved) {
        auto& roster = world.ctx().get<Roster>();
        if (saved.type != nbt::Compound || saved.Real("Version") != 1 || !roster.byId.empty()) {
            return false;
        }
        if (loadAll(world, saved)) {
            return true;
        }
        for (const auto actor : std::exchange(roster.actors, {})) {
            Spawner(world).remove(actor);
        }
        return false;
    }
}
