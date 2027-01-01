#include "server/player/RangedUse.hpp"

#include "network/session/Session.hpp"
#include "server/level/ActorWorlds.hpp"
#include "server/level/Weather.hpp"
#include "server/level/WorldClock.hpp"
#include "server/player/Equipment.hpp"
#include "server/player/PlayerList.hpp"
#include "server/player/component/Cooldowns.hpp"
#include "server/player/component/CrossbowHeld.hpp"
#include "server/player/component/ItemUse.hpp"
#include "server/player/component/Gliding.hpp"
#include "world/actor/component/Components.hpp"
#include "world/actor/projectile/Fishing.hpp"
#include "world/actor/projectile/ProjectileKinds.hpp"
#include "world/actor/projectile/ProjectileRules.hpp"
#include "world/inventory/Durability.hpp"
#include "world/inventory/RangedWeapons.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <string_view>

namespace perlin::server {
    namespace {
        using Type = actor::ProjectileType;

        // What flies when an item is thrown.
        struct Thrown {
            Type type;
            double speed = 1.5;
            float raise = 0.0f; // degrees above the aim
        };

        std::optional<Thrown> ThrownBy(std::string_view item) {
            struct Entry {
                std::string_view name;
                Thrown projectile;
            };
            static constexpr Entry items[] = {
                {"minecraft:snowball", {Type::Snowball}},
                {"minecraft:egg", {Type::Egg}},
                {"minecraft:blue_egg", {Type::Egg}},
                {"minecraft:brown_egg", {Type::Egg}},
                {"minecraft:ender_pearl", {Type::EnderPearl}},
                {"minecraft:experience_bottle", {Type::XpBottle, 0.5, 20.0f}},
                {"minecraft:wind_charge", {Type::WindCharge, projectile_rules::WindPower}},
                {"minecraft:splash_potion", {Type::SplashPotion, 0.5, 20.0f}},
                {"minecraft:lingering_potion", {Type::LingeringPotion, 0.5, 20.0f}},
            };
            for (const auto& entry : items)
                if (entry.name == item)
                    return entry.projectile;
            return std::nullopt;
        }

        struct Launch {
            double x, y, z, vx, vy, vz;
        };

        // Beta offsets the spawn point sideways from the eye. Spread is
        // applied to a normalized direction before multiplying by speed.
        Launch BetaLaunch(const Session& who, const auto& aim, std::mt19937& rng) {
            const double yaw = who.Yaw() * std::numbers::pi / 180.0;
            std::normal_distribution<double> spread(0.0, 0.0075f);
            return {who.X() - std::cos(yaw) * 0.16f, who.Y() - 0.1f,
                    who.Z() - std::sin(yaw) * 0.16f, (aim.x + spread(rng)) * 1.5,
                    (aim.y + spread(rng)) * 1.5,     (aim.z + spread(rng)) * 1.5};
        }

        // The last use before it breaks is not allowed.
        bool WornOut(const Session& who, const ItemStack& trident) {
            return !who.Creative() && trident.damage + 1 >= MaxDurability(trident.networkId);
        }
    }

    RangedUse::RangedUse(const WorldClock& clock, const Weather& weather, const PlayerList& players,
                         ActorWorlds& actors, Equipment& equipment)
        : clock(clock), weather(weather), players(players), actors(actors), equipment(equipment) {}

    RangedUse::Aim RangedUse::AimOf(const Session& who, float turn, float raise) {
        const double yaw = (who.Yaw() + turn) * std::numbers::pi / 180.0;
        const double pitch = (who.Pitch() - raise) * std::numbers::pi / 180.0;
        return {-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    }

    bool RangedUse::Drawn(const ItemStack& item) {
        const std::string name = ItemNameOf(item.networkId);
        return name == "minecraft:bow" || name == "minecraft:crossbow" || name == "minecraft:trident";
    }

    bool RangedUse::CanDraw(Session& who) const {
        const ItemStack& held = who.Inventory().Held();
        const std::string name = ItemNameOf(held.networkId);
        if (name == "minecraft:trident")
            return !WornOut(who, held);
        const bool crossbow = name == "minecraft:crossbow";
        if (crossbow &&
            (who.Is<player::CrossbowHeld>() || clock.tick < who.Get<player::Cooldowns>().crossbow))
            return false;
        return who.Creative() || ranged::Ammo(who.Inventory(), crossbow);
    }

    void RangedUse::Draw(Session& who, const player::ItemUse& use) {
        const ItemStack& held = use.offhand ? who.Inventory().offhand : who.Inventory().MainHeld();
        if (ItemNameOf(held.networkId) == "minecraft:crossbow" && use.ticks >= ranged::ChargeTicks(held))
            LoadCrossbow(who, player::ItemUse(use), true);
    }

    void RangedUse::Release(Session& who, const player::ItemUse& use) {
        const std::string name = ItemNameOf(use.item);
        if (name == "minecraft:crossbow")
            return LoadCrossbow(who, use, false);
        who.StopUsing();
        if (name == "minecraft:bow")
            ReleaseBow(who, use.ticks);
        else
            ReleaseTrident(who, use.ticks);
    }

    void RangedUse::ReleaseBow(Session& who, int ticks) {
        const bool instant = who.Rules().instantBow;
        const float drawn = instant ? 1.0f : static_cast<float>(ticks) / 20.0f;
        const float charge = std::min((drawn * drawn + drawn * 2.0f) / 3.0f, 1.0f);
        if (charge < 0.1f)
            return;
        auto& inventory = who.Inventory();
        const ItemStack bow = inventory.Held();
        ItemStack* ammo = ranged::Ammo(inventory);
        if (!who.Creative() && !ammo)
            return who.SendInventory();
        const bool endless = ammo && bow.Enchant(enchant::Infinity) > 0 && ammo->meta == 0 &&
                             ItemNameOf(ammo->networkId) == "minecraft:arrow";
        const bool pickup = !who.Creative() && !endless;
        const Aim aim = AimOf(who);
        const Launch launch = [&]() -> Launch {
            if (instant)
                return BetaLaunch(who, aim, rng);
            std::normal_distribution<double> off(0.0, 0.0075);
            const double x = aim.x + off(rng), y = aim.y + off(rng), z = aim.z + off(rng);
            const double speed = 3.0 * charge / std::max(1e-6, std::sqrt(x * x + y * y + z * z));
            return {who.X() + aim.x * 0.5,
                    who.Y() - 0.1 + aim.y * 0.5,
                    who.Z() + aim.z * 0.5,
                    x * speed,
                    y * speed,
                    z * speed};
        }();
        const auto arrow = actors.In(who.DimensionId())
                               .Spawn()
                               .projectile(Type::Arrow, launch.x, launch.y, launch.z, launch.vx, launch.vy,
                                           launch.vz, who.Id(), pickup, ammo);
        if (!arrow)
            return who.SendInventory();
        if (!instant && charge >= 1.0f)
            arrow.emplace<actor::Critical>();
        if (const int power = bow.Enchant(enchant::Power); power > 0)
            arrow.get<actor::ImpactDamage>().perSpeed += 0.5f * static_cast<float>(power) + 0.5f;
        if (const int punch = bow.Enchant(enchant::Punch); punch > 0)
            arrow.emplace<actor::Punch>(punch);
        if (bow.Enchant(enchant::Flame) > 0)
            arrow.emplace<actor::Flame>();
        if (ammo && pickup) {
            if (--ammo->count == 0)
                *ammo = {};
            if (ammo == &inventory.offhand)
                who.SendInventory();
            else
                who.SendSlot(static_cast<int>(ammo - inventory.main.data()));
        }
        if (!instant)
            equipment.DamageHeld(who, 1);
        for (Session* s : players.In(who.DimensionId()))
            s->PlaySound("Bow", who.X(), who.Y(), who.Z());
    }

    void RangedUse::LoadCrossbow(Session& who, const player::ItemUse& use, bool held) {
        auto& inventory = who.Inventory();
        const HandInUse hand(inventory, use.offhand);
        const bool ready = use.ticks >= ranged::ChargeTicks(inventory.Held()) &&
                           use.Holds(inventory.Held(), inventory.selected);
        who.StopUsing();
        const bool loaded = ready && ranged::Load(inventory, who.Creative());
        who.SendInventory();
        if (!loaded)
            return;
        who.Set<player::CrossbowHeld>(held);
        who.Get<player::Cooldowns>().crossbow = clock.tick + 2;
        who.PlaySoundTo("item.crossbow.loading.end", who.X(), who.Y(), who.Z(), 1.0f, 1.0f);
    }

    bool RangedUse::FireCrossbow(Session& who) {
        auto& inventory = who.Inventory();
        ItemStack& bow = inventory.HeldRef();
        const auto loaded = ranged::Loaded(bow);
        if (!loaded)
            return false;
        auto& ready = who.Get<player::Cooldowns>().crossbow;
        if (who.Is<player::CrossbowHeld>() || clock.tick < ready || who.Is<player::ItemUse>()) {
            who.SendHeldSlot();
            return true;
        }
        const bool rocket = ranged::IsRocket(*loaded);
        const double speed = rocket ? 1.6 : 3.15;
        int shots = 0;
        for (int i = 0; i < ranged::Shots(bow); ++i) {
            const Aim aim = AimOf(who, i == 1 ? -10.0f : i == 2 ? 10.0f : 0.0f);
            const auto shot = actors.In(who.DimensionId())
                                  .Spawn()
                                  .projectile(rocket ? Type::Firework : Type::Arrow, who.X() + aim.x * 0.5,
                                              who.Y() - 0.1 + aim.y * 0.5, who.Z() + aim.z * 0.5,
                                              aim.x * speed, aim.y * speed, aim.z * speed, who.Id(),
                                              !rocket && !who.Creative() && i == 0, &*loaded);
            if (!shot)
                continue;
            ++shots;
            if (rocket)
                continue;
            if (const int piercing = ranged::Piercing(bow); piercing > 0)
                shot.emplace<actor::Piercing>(piercing);
            shot.get<actor::ImpactDamage>().fixed = 9.0f;
        }
        if (shots == 0) {
            who.SendHeldSlot();
            return true;
        }
        ranged::StoreCharge(bow, nullptr);
        bow.stackId = inventory.NewStackId();
        equipment.DamageHeld(who, rocket ? shots * 3 : shots);
        who.SendInventory();
        ready = clock.tick + 2;
        for (Session* s : players.In(who.DimensionId()))
            s->PlaySoundTo("item.crossbow.shoot", who.X(), who.Y(), who.Z(), 1.0f, 1.0f);
        return true;
    }

    void RangedUse::ReleaseTrident(Session& who, int ticks) {
        ItemStack& held = who.Inventory().HeldRef();
        if (ticks < 10 || WornOut(who, held))
            return who.SendHeldSlot();
        const Aim aim = AimOf(who);
        if (const int riptide = std::clamp(held.Enchant(enchant::Riptide), 0, 3); riptide > 0) {
            if (!weather.WetAt(who.DimensionId(), who.X(), who.Y() - 1.5, who.Y(), who.Z()))
                return who.SendHeldSlot();
            const double speed = 1.5 + 0.5 * riptide;
            who.SetVelocity(aim.x * speed, aim.y * speed + (who.OnGround() ? 0.2 : 0.0), aim.z * speed);
            equipment.DamageHeld(who, 1);
            return;
        }
        constexpr double kSpeed = projectile_rules::TridentPower;
        ItemStack thrown = held;
        if (!who.Creative())
            thrown.damage = static_cast<uint16_t>(thrown.damage + durability::Loss(thrown, 1, false, rng));
        const auto shot = actors.In(who.DimensionId())
                              .Spawn()
                              .projectile(Type::Trident, who.X() + aim.x * 0.5, who.Y() - 0.1 + aim.y * 0.5,
                                          who.Z() + aim.z * 0.5, aim.x * kSpeed, aim.y * kSpeed,
                                          aim.z * kSpeed, who.Id(), !who.Creative(), &thrown);
        if (!shot)
            return who.SendHeldSlot();
        shot.get<actor::Shooter>().account = who.StorageId();
        shot.get<actor::ImpactDamage>().fixed = projectile_rules::TridentThrowDamage;
        auto& trident = shot.get<actor::Trident>();
        trident.loyalty = std::clamp(held.Enchant(enchant::Loyalty), 0, 3);
        trident.impaling = std::clamp(held.Enchant(enchant::Impaling), 0, 5);
        if (!who.Creative())
            held = {};
        who.SendInventory();
        for (Session* s : players.In(who.DimensionId()))
            s->PlaySoundTo("item.trident.throw", who.X(), who.Y(), who.Z(), 1.0f, 1.0f);
    }

    bool RangedUse::Throw(Session& who) {
        const ItemStack& held = who.Inventory().Held();
        if (held.Empty())
            return false;
        const std::string name = ItemNameOf(held.networkId);
        if (name == "minecraft:firework_rocket" && who.Is<player::Gliding>() &&
            ItemNameOf(who.Inventory().armor[1].networkId) == "minecraft:elytra") {
            // The client integrates the boost with the gliding movement it sends.
            if (!who.Creative()) {
                who.Inventory().TakeHeld(1);
                who.SendHeldSlot();
            }
            for (Session* player : players.In(who.DimensionId()))
                player->PlaySoundTo("firework.launch", who.X(), who.Y(), who.Z(), 1, 1);
            return true;
        }
        if (name == "minecraft:crossbow")
            return FireCrossbow(who);
        if (name == "minecraft:fishing_rod")
            return actor::fishing::useRod(actors.In(who.DimensionId()).World(), who);
        const auto thrown = ThrownBy(name);
        if (!thrown)
            return false;
        auto& cooldowns = who.Get<player::Cooldowns>();
        uint64_t* ready = thrown->type == Type::EnderPearl   ? &cooldowns.pearl
                          : thrown->type == Type::WindCharge ? &cooldowns.wind
                                                             : nullptr;
        if (ready && clock.tick < *ready) {
            who.SendHeldSlot();
            return true;
        }
        const Aim aim = AimOf(who, 0.0f, thrown->raise);
        const bool classic =
            who.Rules().instantBow && (thrown->type == Type::Snowball || thrown->type == Type::Egg);
        const auto launch =
            classic ? BetaLaunch(who, aim, rng)
                    : Launch{who.X() + aim.x * 0.3, who.Y() - 0.1 + aim.y * 0.3, who.Z() + aim.z * 0.3,
                             aim.x * thrown->speed, aim.y * thrown->speed,       aim.z * thrown->speed};
        if (!actors.In(who.DimensionId())
                 .Spawn()
                 .projectile(thrown->type, launch.x, launch.y, launch.z, launch.vx, launch.vy, launch.vz,
                             who.Id(), false, &held)) {
            who.SendHeldSlot();
            return true;
        }
        if (ready) {
            const bool wind = thrown->type == Type::WindCharge;
            proto::ClientStartItemCooldownPacket cooldown;
            cooldown.category = wind ? "wind_charge" : "ender_pearl";
            cooldown.duration = wind ? 10 : 20;
            *ready = clock.tick + static_cast<uint64_t>(cooldown.duration);
            who.Send(cooldown);
        }
        for (Session* s : players.In(who.DimensionId()))
            s->PlaySound("Throw", who.X(), who.Y(), who.Z(), -1, actor::projectileDef(thrown->type).id);
        if (!who.Creative()) {
            who.Inventory().TakeHeld(1);
            who.SendHeldSlot();
        }
        who.NoteActive();
        return true;
    }
}
