#include "server/blocks/ItemOnBlock.hpp"

#include "network/session/Session.hpp"
#include "server/blocks/Buckets.hpp"
#include "server/blocks/Fire.hpp"
#include "server/blocks/RandomTicks.hpp"
#include "server/level/ActorWorlds.hpp"
#include "server/level/Portals.hpp"
#include "server/player/PlayerList.hpp"
#include "world/actor/mob/MobRegistry.hpp"
#include "world/actor/access/Body.hpp"
#include "world/actor/component/Boat.hpp"
#include "world/actor/component/Definition.hpp"
#include "world/actor/projectile/Flight.hpp"
#include "world/level/block/Waterlog.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/end/DragonFight.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::server {
    namespace {
        void TakeOne(Session& by) {
            if (by.Creative())
                return;
            by.Inventory().TakeHeld(1);
            by.SendHeldSlot();
        }
    }

    ItemOnBlock::ItemOnBlock(LevelBlocks& blocks, Buckets& buckets, Fire& fire, Portals& portals,
                             DragonFight& fight, ActorWorlds& actors, const PlayerList& players,
                             RandomTicks& growth)
        : blocks(blocks), buckets(buckets), fire(fire), portals(portals), fight(fight), actors(actors),
          players(players), growth(growth) {}

    bool ItemOnBlock::Use(Session& by, const BlockPos& at, int face, const CatalogItem& item) {
        const std::string& n = item.name;
        if (n == "minecraft:firework_rocket") {
            const auto spot = at.Beside(face);
            const auto space = blocks.Read(spot);
            if (!space || BlockSolid(*space) || !by.Rules().CanBuild(spot.y) || !by.InReach(at.x, at.y, at.z))
                return false;
            const auto& held = by.Inventory().Held();
            const auto rocket = actors.In(at.dimension)
                                    .Spawn()
                                    .projectile(actor::ProjectileType::Firework, spot.x + 0.5, spot.y + 0.1,
                                                spot.z + 0.5, 0.0, 0.65, 0.0, by.Id(), false, &held);
            if (!rocket)
                return false;
            TakeOne(by);
            for (Session* player : players.In(at.dimension))
                player->PlaySoundTo("firework.launch", spot.x + 0.5, spot.y + 0.1, spot.z + 0.5, 1, 1);
            return true;
        }
        if (n.ends_with("_hoe")) {
            bool wear = false;
            if (!growth.Till(at, wear))
                return false;
            if (wear) {
                by.DamageHeld(1);
                const auto soil = blocks.Read(at).value_or(BlockRegistry::kAir);
                for (auto* player : players.In(at.dimension))
                    player->PlaySound("ItemUseOn", at.x + 0.5, at.y + 0.5, at.z + 0.5,
                                      BlockRegistry::Instance().Hash(soil));
            }
            return true;
        }
        if (n == "minecraft:bone_meal" && growth.Fertilize(at, by.Creative())) {
            TakeOne(by);
            for (Session* player : players.In(at.dimension)) {
                player->PlaySound("BoneMealUse", at.x + 0.5, at.y + 0.5, at.z + 0.5);
                player->SpawnParticle("minecraft:crop_growth_emitter", at.x + 0.5, at.y + 0.5, at.z + 0.5);
            }
            return true;
        }
        if (actor::boatVariant(n) >= 0) {
            const auto base = blocks.Read(at);
            if (!base)
                return false;
            const bool onWater = waterlog::IsWater(*base);
            const auto spot = onWater ? at : at.Beside(face);
            const auto below = blocks.Read(spot);
            const auto above = blocks.Read(spot.Up());
            if (!below || !above || BlockSolid(*above) || (!onWater && BlockSolid(*below)) ||
                !by.InReach(spot.x, spot.y, spot.z))
                return false;
            const int depth = bedrock::Blocks::Get().Int(*below, "liquid_depth").value_or(0);
            const double surface = depth >= 8 ? 1.0 : (8 - depth) / 9.0;
            const double height = waterlog::IsWater(*below) ? surface - 0.15 : 0;
            auto& dimension = actors.In(at.dimension);
            const actor::Position pos{spot.x + 0.5, spot.y + height, spot.z + 0.5};
            // Bedrock refuses a boat that overlaps another entity (MCPE-178055).
            const double boatLoY = pos.y - 0.375, boatHiY = boatLoY + 0.455;
            const auto overlaps = [&](double x0, double y0, double z0, double x1, double y1, double z1) {
                return x0 < pos.x + 0.7 && x1 > pos.x - 0.7 && y0 < boatHiY && y1 > boatLoY &&
                       z0 < pos.z + 0.7 && z1 > pos.z - 0.7;
            };
            auto& world = dimension.World();
            for (const auto other : world.view<actor::Boat>()) {
                const auto& p = world.get<actor::Position>(other);
                if (overlaps(p.x - 0.7, p.y - 0.375, p.z - 0.7, p.x + 0.7, p.y + 0.08, p.z + 0.7))
                    return false;
            }
            for (Session* other : players.In(at.dimension)) {
                if (!other->InGame() || other->Dead() || other->Spectator() || other->Visitor() ||
                    other->ChangingDimension())
                    continue;
                const double feet = other->Y() - Session::kEyeHeight;
                if (overlaps(other->X() - 0.3, feet, other->Z() - 0.3, other->X() + 0.3, feet + 1.8,
                             other->Z() + 0.3))
                    return false;
            }
            for (const auto [entity, p] : world.view<const actor::Position>().each()) {
                if (world.all_of<actor::Boat>(entity) || !world.all_of<actor::Definition>(entity))
                    continue;
                const auto body = actor::bodyOf(world, entity);
                if (overlaps(p.x - body.width * 0.5, p.y, p.z - body.width * 0.5, p.x + body.width * 0.5,
                             p.y + body.height, p.z + body.width * 0.5))
                    return false;
            }
            if (!dimension.Spawn().boat(n, pos, by.Yaw() + 90.f))
                return false;
            TakeOne(by);
            for (Session* s : players.In(at.dimension))
                if (onWater) {
                    s->PlaySound("Splash", spot.x + 0.5, spot.y + surface, spot.z + 0.5);
                    for (int k = 0; k < 8; ++k) {
                        const double a = k * 0.785398;
                        s->SpawnParticle("minecraft:water_splash_particle_manual",
                                         spot.x + 0.5 + std::cos(a) * 0.6, spot.y + surface + 0.05,
                                         spot.z + 0.5 + std::sin(a) * 0.6);
                    }
                } else {
                    s->PlaySound("Place", pos.x, pos.y, pos.z, BlockRegistry::Instance().Hash(*base));
                }
            return true;
        }
        if (n == "minecraft:bucket")
            return buckets.Fill(by, at);
        if (n.ends_with("_bucket"))
            return buckets.Pour(by, n, at, face);
        if (n == "minecraft:flint_and_steel" || n == "minecraft:fire_charge")
            return Ignite(by, at, face, n == "minecraft:fire_charge");
        if (n.ends_with("_spawn_egg"))
            return Hatch(by, at, face, n);
        if (n.ends_with("_shulker_box"))
            return WashBox(by, at, item);
        if (n == "minecraft:end_crystal")
            return fight.UseEndCrystal(by, at.x, at.y, at.z);
        return n == "minecraft:ender_eye" && SetEye(by, at);
    }

    bool ItemOnBlock::Ignite(Session& by, const BlockPos& at, int face, bool charge) {
        if (bedrock::Blocks::Get().NameIs(blocks.Read(at).value_or(BlockRegistry::kAir), "minecraft:tnt")) {
            if (!actors.In(at.dimension).Spawn().tnt(at.x + 0.5, at.y, at.z + 0.5, 80))
                return false;
            blocks.Write(at, BlockRegistry::kAir);
        } else {
            const BlockPos spot = at.Beside(face);
            if (!portals.Light(spot) && !fire.Light(spot))
                return false;
            for (Session* s : players.In(at.dimension))
                s->PlaySound("Ignite", spot.x + 0.5, spot.y + 0.5, spot.z + 0.5);
        }
        if (charge) {
            TakeOne(by);
        } else if (!by.Creative()) {
            by.DamageHeld(1);
            by.SendHeldSlot();
        }
        return true;
    }

    bool ItemOnBlock::Hatch(Session& by, const BlockPos& at, int face, const std::string& egg) {
        const std::string mob = egg.substr(0, egg.size() - std::string_view("_spawn_egg").size());
        const BlockPos spot = at.Beside(face);
        const auto there = blocks.Read(spot);
        if (!MobRegistry::Instance().Find(mob) || !there || BlockSolid(*there) ||
            !by.InReach(spot.x, spot.y, spot.z) ||
            !actors.In(at.dimension).Spawn().mob(mob, spot.x + 0.5, spot.y, spot.z + 0.5, true))
            return false;
        TakeOne(by);
        return true;
    }

    bool ItemOnBlock::WashBox(Session& by, const BlockPos& at, const CatalogItem& box) {
        constexpr int kLevel = 2; // of the six steps of a full cauldron
        const auto& all = bedrock::Blocks::Get();
        const uint16_t cauldron = blocks.Read(at).value_or(BlockRegistry::kAir);
        const CatalogItem* plain = BlockCatalog::Instance().ItemByName("minecraft:undyed_shulker_box");
        const std::string* liquid = all.Text(cauldron, "cauldron_liquid");
        const int water = all.Int(cauldron, "fill_level").value_or(0);
        if (!plain || plain->networkId == box.networkId || !liquid || *liquid != "water" || water == 0)
            return false;
        blocks.Write(at, all.With(cauldron, "fill_level", std::max(0, water - kLevel)));
        ItemStack& held = by.Inventory().HeldRef();
        held = held.As(plain->networkId);
        held.stackId = by.Inventory().NewStackId();
        by.SendHeldSlot();
        for (Session* s : players.In(at.dimension))
            s->SendLevelEvent(3503, at.x + 0.5, at.y + 0.5, at.z + 0.5);
        return true;
    }

    bool ItemOnBlock::HasEye(const BlockPos& at) const {
        const uint16_t block = blocks.Read(at).value_or(BlockRegistry::kAir);
        return bedrock::Blocks::Get().Flag(block, "end_portal_eye_bit");
    }

    bool ItemOnBlock::SetEye(Session& by, const BlockPos& at) {
        if (!by.Rules().endDimension)
            return false;
        const auto& all = bedrock::Blocks::Get();
        const uint16_t frame = blocks.Read(at).value_or(BlockRegistry::kAir);
        if (!all.NameIs(frame, "minecraft:end_portal_frame") || HasEye(at))
            return false;
        blocks.Write(at, all.With(frame, "end_portal_eye_bit", true));
        TakeOne(by);
        for (Session* s : players.In(at.dimension))
            s->PlaySound("EnderEyePlaced", at.x + 0.5, at.y + 0.5, at.z + 0.5);
        OpenEndPortal(at);
        return true;
    }

    // The portal opens when the twelve frames around it have their eyes.
    void ItemOnBlock::OpenEndPortal(const BlockPos& frame) {
        const auto complete = [this](const BlockPos& centre) {
            for (int k = -1; k <= 1; k++)
                if (!HasEye(centre.Offset(k, 0, -2)) || !HasEye(centre.Offset(k, 0, 2)) ||
                    !HasEye(centre.Offset(-2, 0, k)) || !HasEye(centre.Offset(2, 0, k)))
                    return false;
            return true;
        };
        for (int dx = -2; dx <= 2; dx++)
            for (int dz = -2; dz <= 2; dz++) {
                const BlockPos centre = frame.Offset(dx, 0, dz);
                if (!complete(centre))
                    continue;
                const uint16_t portal = BlockCatalog::Instance().DefaultBlock("end_portal");
                for (int px = -1; px <= 1; px++)
                    for (int pz = -1; pz <= 1; pz++)
                        blocks.Write(centre.Offset(px, 0, pz), portal);
                for (Session* s : players.In(centre.dimension))
                    s->PlaySound("EndPortalCreated", centre.x + 0.5, centre.y + 0.5, centre.z + 0.5);
                return;
            }
    }
}
