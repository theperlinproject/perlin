// Java 1.8.9 click handling: Minecraft.clickMouse, rightClickMouse, middleClickMouse and
// sendClickBlockToController, with PlayerControllerMP's block-breaking state machine. Key
// presses are queued per frame and consumed in the game tick, as KeyBinding.isPressed is in
// Minecraft.runTick, so the packets of one tick keep the reference order: dig, use and
// swing packets precede the tick's C03 movement packet.
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "world/movement/Java189Physics.hpp"
#include "world/movement/Java1201Physics.hpp"
#include "world/movement/Java189Interact.hpp"
#include "world/movement/Java189Mining.hpp"
#include "world/movement/java/1.12.2/Interaction.hpp"
#include "world/movement/java/1.12.2/Mining.hpp"
#include "world/movement/java/1.12.2/Physics.hpp"
#include "network/JavaWindows.hpp"
#include "network/Java1201Play.hpp"
#include "network/Java1201Traits.hpp"
#include "util/JsonValue.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::interaction {
    namespace {
        using namespace physics::java189;
        using namespace physics::java189::interact;

        physics::Box CombatBox(const entity::Entity& entity) {
            const double half = entity.boxWidth / 2.0;
            return {entity.pos.x - half,
                    entity.pos.y,
                    entity.pos.z - half,
                    entity.pos.x + half,
                    entity.pos.y + entity.boxHeight,
                    entity.pos.z + half};
        }

        void PredictImpulse(GameSession& live, const entity::Entity& target, float yaw, int level,
                            bool sweep) {
            using namespace physics::java1201;
            Velocity velocity{target.vel.x, target.vel.y, target.vel.z};
            if (sweep || target.isPlayer) {
                const double strength = sweep ? double(0.4f) : double(level * 0.5f);
                const float angle = yaw * 0.017453292f;
                velocity = LivingKnockback(velocity, target.onGround, target.javaKnockbackResistance,
                                           strength, JavaSin(angle), -JavaCos(angle));
            } else {
                velocity = ObjectKnockback(velocity, level, yaw);
            }

            live.Entities().PredictJavaImpulse(target, {velocity[0], velocity[1], velocity[2]});
        }

        void PredictSweep(GameSession& live, const physics::State& state, const entity::Entity& target) {
            const auto primary = CombatBox(target);
            for (const auto& candidate : live.Entities().Snapshot()) {
                if (!candidate.javaEdition || candidate.isSelf || candidate.spectator ||
                    candidate.runtimeId == target.runtimeId || candidate.runtimeId == live.GetRuntimeId())
                    continue;

                const bool living = candidate.isPlayer || candidate.health >= 0 ||
                                    candidate.attributes.contains("minecraft:health") ||
                                    candidate.type == "minecraft:armor_stand";
                if (!living || candidate.boxWidth <= 0 || candidate.boxHeight <= 0)
                    continue;

                if (!physics::java1201::WithinSweep(state, primary, CombatBox(candidate)))
                    continue;

                if (!live.JavaAllied(candidate.isPlayer ? candidate.name : candidate.uuid))
                    PredictImpulse(live, candidate, state.yaw, 0, true);
            }
        }

        bool BorderContains(GameSession& live, int x, int z) {
            const auto b = live.JavaBorder();
            if (!b.active)
                return true;
            // WorldBorder.contains(BlockPos)
            return static_cast<double>(x + 1) > b.minX && static_cast<double>(x) < b.maxX &&
                   static_cast<double>(z + 1) > b.minZ && static_cast<double>(z) < b.maxZ;
        }
        uint16_t RawAt(GameSession& live, int x, int y, int z) {
            if (y < (live.ServerProtocol() == 763 ? -64 : 0) ||
                y > (live.ServerProtocol() == 763 ? 319 : 255))
                return 0;
            return live.NetLevel().GetJavaBlock(x, y, z).value_or(0);
        }
        bool Sword(int id) { return id == 267 || id == 268 || id == 272 || id == 276 || id == 283; }
        // Entity.preventEntitySpawning: the entities World.checkNoEntityCollision rejects.
        bool Blocks(const entity::Entity& e) {
            if (e.isItem)
                return false;
            static constexpr std::string_view passive[] = {
                "minecraft:xp_orb", "minecraft:arrow", "minecraft:snowball", "minecraft:egg", "minecraft:fireball",
                "minecraft:small_fireball", "minecraft:ender_pearl", "minecraft:wither_skull", "minecraft:item_frame",
                "minecraft:eye_of_ender_signal", "minecraft:splash_potion", "minecraft:xp_bottle",
                "minecraft:fireworks_rocket", "minecraft:leash_knot", "minecraft:fishing_hook", "minecraft:painting",
                "minecraft:lightning_bolt", "minecraft:item"};
            return std::ranges::find(passive, e.type) == std::end(passive);
        }
        // Material.circuits: an anvil may replace these (World.canBlockBePlaced).
        bool Circuits(int id) {
            switch (id) { case 27: case 28: case 50: case 55: case 65: case 66: case 69: case 75: case 76: case 77: case 93: case 94:
            case 131: case 132: case 140: case 144: case 149: case 150: case 157: return true; default: return false; }
        }
        // ItemBlock subclasses above the block ids (ItemBanner places the standing banner).
        int ItemBlockOf(int item, bool modern) {
            return item == 425 ? 176 : IsItemBlock(item) || (modern && physics::java1122::IsNewItemBlock(item)) ? item : 0;
        }
        bool ItemSlab(int id, bool modern) { return Slab(id) || (modern && id == 205); }
        int ItemDoubleSlab(int id) { return id == 205 ? 204 : DoubleSlab(id); }
        std::string ShortName(std::string n) { if (n.starts_with("minecraft:")) n.erase(0, 10); return n; }
        // An ItemReed or seed-like item and the block it places.
        int ReedBlock(int item) {
            switch (item) {
            case 338: return 83; case 354: return 92; case 356: return 93; case 404: return 149; case 379: return 117;
            case 380: return 118; case 390: return 140; case 287: return 132; case 331: return 55;
            default: return 0;
            }
        }
    }

    void Player::JavaSwing(GameSession& live, bool offhand) {
        // EntityPlayerSP.swingItem: the animation may already be running, C0A is always sent.
        if (offhand && (live.IsJava1122() || live.ServerProtocol() == 763))
            handRenderer.SwingOffhand();
        else
            SwingHand();

        live.SendJavaSwing(offhand);
    }

    std::string Player::JavaBlockName(GameSession& live, int x, int y, int z) const {
        bool loaded = false;
        const uint16_t id = live.NetLevel().GetBlock(x, y, z, loaded);
        return loaded ? blockPalette.Name(id) : std::string();
    }

    // Block.getPlayerRelativeBlockHardness.
    float Player::JavaRelativeHardness(GameSession& live, int x, int y, int z, uint16_t raw) const {
        const auto& held = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        const std::string name = JavaBlockName(live, x, y, z);
        MiningConditions c;
        c.item = held.Empty() ? std::string_view{} : std::string_view{held.name};
        c.onGround = player.State().onGround;
        for (const auto& [id, level] : held.enchants)
            if (id == 32) c.efficiency = std::max(c.efficiency, level);
        for (const auto& [id, level] : hudState.armorItems[0].enchants)
            if (id == 6 && level > 0) c.aquaAffinity = true;
        for (const auto& fx : live.GetEffects()) {
            if (fx.id == 3) c.haste = std::max(c.haste, fx.amplifier + 1);
            if (fx.id == 4) c.fatigue = std::max(c.fatigue, fx.amplifier + 1);
        }
        const auto& state = player.State();
        if (live.ServerProtocol() == 763) {
            const auto states = live.NetLevel().JavaStatesSnapshot(x >> 4, z >> 4);
            const auto wire = states ? states->WireState(x, y, z) : UINT16_MAX;
            if (wire != UINT16_MAX) {
                const auto px = Floor(state.x);
                const auto pz = Floor(state.z);
                const auto column = live.NetLevel().JavaStatesSnapshot(px >> 4, pz >> 4);
                const float height = state.HorizontalPose() ? 0.4f : player.Sneaking() ? 1.27f : 1.62f;
                const double eye = state.y + height - 0.1111111119389534;
                const int py = Floor(eye);
                if (column) {
                    const auto* block = java::v763::Properties(column->WireState(px, py, pz));
                    const auto* above = java::v763::Properties(column->WireState(px, py + 1, pz));
                    c.headInWater = block && block->fluid == 1 &&
                                    ((above && above->fluid == 1) || eye < py + block->fluidHeight);
                }

                return live.JavaMiningProgress(wire, c);
            }
        }

        const double eye =
            state.y + (live.IsJava1122() ? physics::java1122::EyeHeight(state, player.Sneaking(),
                                                                        live.Sleeping(), state.gliding)
                                         : (player.Sneaking() ? kSneakEyeHeight : kEyeHeight));
        const int ey = Floor(eye);
        c.headInWater = EyeInWater(RawAt(live, Floor(state.x), ey, Floor(state.z)), eye - ey);
        const auto data = destroy::Lookup(name);
        MiningTool fallback = MiningTool::None;
        switch (data.tool) {
        case 1: fallback = MiningTool::Pickaxe; break; case 2: fallback = MiningTool::Axe; break;
        case 3: fallback = MiningTool::Shovel; break; case 5: fallback = MiningTool::Shears; break;
        case 6: fallback = MiningTool::Sword; break; default: break;
        }
        const MiningBlock provisional{data.hardness, fallback, data.harvestLevel};
        return MiningProgress(raw, live.IsJava1122() ? physics::java1122::MiningProfile(raw, provisional)
                                                    : MiningProfile(raw, provisional), c);
    }

    // PlayerControllerMP.isHittingPosition: same block and the same held item (metadata is
    // ignored for damageable items).
    bool Player::JavaHittingPosition(GameSession& live, int x, int y, int z) const {
        const java::Slot held = live.JavaHeldStack();
        const auto& was = javaCtl.item;
        bool same = java::Empty(was) && java::Empty(held);
        if (!java::Empty(was) && !java::Empty(held))
            same = held.id == was.id && java::SameTag(held, was) && (java::Damageable(held.id) || held.damage == was.damage);
        return x == javaCtl.x && y == javaCtl.y && z == javaCtl.z && same;
    }

    // The adventure-mode rules shared by clickBlock and onPlayerDestroyBlock.
    bool Player::JavaMayEdit(GameSession& live, int x, int y, int z) const {
        const int type = live.GameType();
        if (type == 6)
            return false;
        if (type != 2)
            return true;
        const auto& held = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        if (held.Empty())
            return false;
        std::string name = JavaBlockName(live, x, y, z);
        if (name.starts_with("minecraft:")) name.erase(0, 10);
        return std::ranges::any_of(held.canDestroy, [&](std::string n) {
            if (n.starts_with("minecraft:")) n.erase(0, 10);
            return n == name;
        });
    }

    // PlayerControllerMP.onPlayerDestroyBlock.
    bool Player::JavaDestroyBlock(GameSession& live, int x, int y, int z) {
        const int type = live.GameType();
        if (type == 1 && Sword(live.JavaHeldStack().id))
            return false;
        const uint16_t raw = RawAt(live, x, y, z);
        if (!JavaMayEdit(live, x, y, z) || raw == 0)
            return false;
        FinishBlockBreak(live, x, y, z, JavaBlockName(live, x, y, z));
        javaCtl.y = -1;
        return true;
    }

    // PlayerControllerMP.clickBlockCreative: World.extinguishFire, otherwise destroy.
    void Player::JavaClickBlockCreative(GameSession& live, int x, int y, int z, int face) {
        const int fx = x + kFaceOffset[face][0], fy = y + kFaceOffset[face][1], fz = z + kFaceOffset[face][2];
        if (BlockId(RawAt(live, fx, fy, fz)) == 51) {
            live.PredictJavaBreak(fx, fy, fz);
            sounds.PlayBlockEvent("minecraft:fire", "break", glm::dvec3(fx + 0.5, fy + 0.5, fz + 0.5));
            return;
        }
        JavaDestroyBlock(live, x, y, z);
    }

    // PlayerControllerMP.clickBlock.
    bool Player::JavaClickBlock(GameSession& live, int x, int y, int z, int face) {
        const uint16_t raw = RawAt(live, x, y, z);
        if (live.GameType() == 6 || (live.GameType() == 2 && !JavaMayEdit(live, x, y, z)))
            return false;
        if (!BorderContains(live, x, z))
            return false;
        if (dispatchModInteract(abi::InteractKind::StartBreak, x, y, z, face, 0))
            return false;
        if (live.GameType() == 1) {
            live.SendJavaDigging(0, x, y, z, face);
            JavaClickBlockCreative(live, x, y, z, face);
            javaCtl.hitDelay = 5;
        } else if (!javaCtl.hitting || !JavaHittingPosition(live, x, y, z)) {
            if (javaCtl.hitting)
                live.SendJavaDigging(1, javaCtl.x, javaCtl.y, javaCtl.z, face);
            live.SendJavaDigging(0, x, y, z, face);
            const bool solid = raw != 0;
            if (solid && JavaRelativeHardness(live, x, y, z, raw) >= 1.0f) {
                JavaDestroyBlock(live, x, y, z);
            } else {
                javaCtl.hitting = true;
                javaCtl.x = x;
                javaCtl.y = y;
                javaCtl.z = z;
                javaCtl.item = live.JavaHeldStack();
                javaCtl.damage = 0.0f;
                javaCtl.stepSound = 0.0f;
                localCrack.active = false;
            }
        }
        return true;
    }

    // PlayerControllerMP.onPlayerDamageBlock.
    bool Player::JavaDamageBlock(GameSession& live, int x, int y, int z, int face) {
        live.JavaSyncHeldItem();
        if (javaCtl.hitDelay > 0) {
            --javaCtl.hitDelay;
            return true;
        }
        if (live.GameType() == 1 && BorderContains(live, x, z)) {
            javaCtl.hitDelay = 5;
            live.SendJavaDigging(0, x, y, z, face);
            JavaClickBlockCreative(live, x, y, z, face);
            return true;
        }
        if (!JavaHittingPosition(live, x, y, z))
            return JavaClickBlock(live, x, y, z, face);
        const uint16_t raw = RawAt(live, x, y, z);
        if (raw == 0) {
            javaCtl.hitting = false;
            return false;
        }
        javaCtl.damage += JavaRelativeHardness(live, x, y, z, raw);
        const std::string name = JavaBlockName(live, x, y, z);
        if (std::fmod(javaCtl.stepSound, 4.0f) == 0.0f)
            sounds.PlayBlockEvent(name, "hit", glm::dvec3(x + 0.5, y + 0.5, z + 0.5));
        ++javaCtl.stepSound;
        if (javaCtl.damage >= 1.0f) {
            javaCtl.hitting = false;
            live.SendJavaDigging(2, x, y, z, face);
            JavaDestroyBlock(live, x, y, z);
            javaCtl.damage = 0.0f;
            javaCtl.stepSound = 0.0f;
            javaCtl.hitDelay = 5;
        }
        const int stage = static_cast<int>(javaCtl.damage * 10.0f) - 1;
        localCrack = {stage >= 0, x, y, z, std::clamp(stage, 0, 9), std::clamp(javaCtl.damage, 0.0f, 1.0f)};
        return true;
    }

    // PlayerControllerMP.resetBlockRemoving.
    void Player::JavaResetBlockRemoving(GameSession& live) {
        if (!javaCtl.hitting)
            return;
        live.SendJavaDigging(1, javaCtl.x, javaCtl.y, javaCtl.z, 0);
        live.ClearCrack(javaCtl.x, javaCtl.y, javaCtl.z);
        javaCtl.hitting = false;
        javaCtl.damage = 0.0f;
        localCrack.active = false;
    }

    // Minecraft.sendClickBlockToController.
    void Player::JavaSendClickBlockToController(GameSession& live, bool leftClick) {
        if (!leftClick)
            javaCtl.leftClickCounter = 0;
        if (javaCtl.leftClickCounter > 0 || usingItem)
            return;
        if (leftClick && aimHit.kind == AimHit::Kind::Block) {
            const int x = aimHit.bx, y = aimHit.by, z = aimHit.bz, face = std::clamp(aimHit.face, 0, 5);
            const uint16_t raw = RawAt(live, x, y, z);
            if (raw != 0 && JavaDamageBlock(live, x, y, z, face)) {
                bool loaded = false;
                const uint16_t id = live.NetLevel().GetBlock(x, y, z, loaded);
                if (loaded && id)
                    particles.Crack(x, y, z, face, id);
                JavaSwing(live);
            }
        } else {
            JavaResetBlockRemoving(live);
        }
    }

    void Player::JavaAttack1201(GameSession& live, const entity::Entity& target, bool charged) {
        const auto held = live.JavaHeldStack();
        const auto item = held.id == 403 ? java::v763::ItemDetails{} : java::v763::DescribeItem(held);
        physics::java1201::AttackInput input;
        input.charged = charged;
        input.sprinting = player.Sprinting();
        input.speed = live.JavaMovementSpeed();
        input.riding = live.RidingUid() != 0;
        input.sword = java::v763::SlotName(held).ends_with("_sword");
        for (const auto& effect : live.GetEffects()) {
            if (effect.id == 15)
                input.blind = true;
        }

        bool enchantedHit = false;
        for (const auto& [id, level] : item.display.enchants) {
            if (id == 19)
                input.knockback = std::clamp(level, 0, 255);
            if (id == 16 && level > 0)
                enchantedHit = true;
        }

        const auto& state = player.State();
        const auto attack = physics::java1201::PredictAttack(state, input, target.type);
        if (!attack.accepted)
            return;

        if (attack.knockback > 0) {
            PredictImpulse(live, target, state.yaw, attack.knockback, false);
            player.JavaAttackKnockback(live);
        }

        if (attack.sweep)
            PredictSweep(live, state, target);

        if (attack.critical)
            particles.AddJavaCrit(target.runtimeId, target.pos, target.boxWidth, target.boxHeight, false);
        if (enchantedHit)
            particles.AddJavaCrit(target.runtimeId, target.pos, target.boxWidth, target.boxHeight, true);
    }

    // Minecraft.clickMouse.
    void Player::JavaClickMouse(GameSession& live) {
        if (javaCtl.leftClickCounter > 0)
            return;
        const bool modern = live.ServerProtocol() == 763;
        if (!modern && !live.IsJava1122())
            JavaSwing(live);

        const bool creative = live.GameType() == 1;
        if (aimHit.kind == AimHit::Kind::Entity) {
            if (dispatchModInteract(abi::InteractKind::Attack, 0, 0, 0, 0, aimHit.entity))
                return;
            entity::Entity target;
            const bool known = live.Entities().Find(aimHit.entity, target);
            live.SendJavaAttack(aimHit.entity);

            const bool strong = live.JavaSprintAttackBonus();
            live.JavaResetAttackCooldown();
            if (modern) {
                if (known && live.GameType() != 6)
                    JavaAttack1201(live, target, strong);

                JavaSwing(live);
                return;
            }

            // attackTargetEntityWithCurrentItem runs on the client outside spectator mode.
            if (known && live.GameType() != 6 && AttackKnocksBack(target.type, target.isPlayer)) {
                int knockback = strong && player.Sprinting() ? 1 : 0;
                for (const auto& [id, level] : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)].enchants)
                    if (id == 19) knockback += level;
                if (knockback > 0)
                    player.JavaAttackKnockback(live);
            }
            if (live.IsJava1122()) JavaSwing(live);
            return;
        }
        if (aimHit.kind == AimHit::Kind::Block && RawAt(live, aimHit.bx, aimHit.by, aimHit.bz) != 0) {
            JavaClickBlock(live, aimHit.bx, aimHit.by, aimHit.bz, std::clamp(aimHit.face, 0, 5));
            if (modern || live.IsJava1122())
                JavaSwing(live);

            return;
        }

        if (!creative)
            javaCtl.leftClickCounter = 10;

        if (modern || live.IsJava1122()) {
            live.JavaResetAttackCooldown();
            JavaSwing(live);
        }
    }

    // World.canBlockBePlaced(block, pos, false, side, null, stack).
    bool Player::JavaCanBlockBePlaced(GameSession& live, int block, int x, int y, int z, int face) {
        if (y < (live.ServerProtocol() == 763 ? -64 : 0) || y > (live.ServerProtocol() == 763 ? 319 : 255))
            return false;
        auto placementBox = DefaultCollision(block);
        if (live.IsJava1122()) {
            if (block == 207 || block == 217) placementBox.reset();
            else if (block == 205) placementBox = BoxY{0, 0, 0, 1, .5, 1};
            else if (block == 198) placementBox = BoxY{.375, 0, .375, .625, 1, .625};
        }
        if (const auto box = placementBox) {
            const double x0 = x + box->minX, y0 = y + box->minY, z0 = z + box->minZ;
            const double x1 = x + box->maxX, y1 = y + box->maxY, z1 = z + box->maxZ;
            const auto hits = [&](double ax, double ay, double az, double bx, double by, double bz) {
                return bx > x0 && ax < x1 && by > y0 && ay < y1 && bz > z0 && az < z1;
            };
            const auto& s = player.State();
            if (hits(s.x - 0.3, s.y, s.z - 0.3, s.x + 0.3, s.y + (live.IsJava1122() ? double(s.collisionHeight) : 1.8), s.z + 0.3))
                return false;
            if (view.entities)
                for (const entity::Entity& e : *view.entities) {
                    if (e.runtimeId == live.GetRuntimeId() || !Blocks(e))
                        continue;
                    const auto hb = entityRenderer.HitBox(e);
                    const double w = hb.first * 0.5;
                    if (hits(e.pos.x - w, e.pos.y, e.pos.z - w, e.pos.x + w, e.pos.y + hb.second, e.pos.z + w))
                        return false;
                }
        }
        const uint16_t target = RawAt(live, x, y, z);
        const int tid = BlockId(target);
        if (Circuits(tid) && block == 145)
            return true;
        int light = 0;
        if (block == 39 || block == 40) light = live.NetLevel().GetJavaLight(x, y, z).value_or(0);
        if (live.IsJava1122() && block == 207)
            return MaterialReplaceable(tid) && BlockId(RawAt(live, x, y - 1, z)) == 60;
        return MaterialReplaceable(tid) && CanPlaceAt(block, x, y, z, face, [&](int a, int b, int c) { return RawAt(live, a, b, c); }, light);
    }

    // ItemBlock.canPlaceBlockOnSide (ItemSlab merges with a matching single slab).
    bool Player::JavaCanPlaceItemBlock(GameSession& live, const java::Slot& held, int x, int y, int z, int face) {
        const uint16_t clicked = RawAt(live, x, y, z);
        const int ox = x + kFaceOffset[face][0], oy = y + kFaceOffset[face][1], oz = z + kFaceOffset[face][2];
        if (ItemSlab(held.id, live.IsJava1122())) {
            const bool top = (BlockMeta(clicked) & 8) != 0;
            if (BlockId(clicked) == held.id && (BlockMeta(clicked) & 7) == (held.damage & 7) &&
                ((face == 1 && !top) || (face == 0 && top)))
                return true;
            const uint16_t next = RawAt(live, ox, oy, oz);
            if (BlockId(next) == held.id && (BlockMeta(next) & 7) == (held.damage & 7))
                return true;
        }
        const int block = ItemBlockOf(held.id, live.IsJava1122());
        if (BlockId(clicked) == 78)
            return JavaCanBlockBePlaced(live, block, x, y, z, 1);
        if (!Replaceable(clicked, RawAt(live, x, y - 1, z)))
            return JavaCanBlockBePlaced(live, block, ox, oy, oz, face);
        return JavaCanBlockBePlaced(live, block, x, y, z, face);
    }

    // Item.onItemUse on the client. Successful placements are predicted locally, as the
    // reference client sets the block state before the server's S23 arrives.
    bool Player::JavaItemOnUse(GameSession& live, const java::Slot& held, int x, int y, int z, int face, float hx,
                               float hy, float hz, bool offhand) {
        (void)hx;
        (void)hz;
        const int type = live.GameType();
        const bool creative = type == 1, allowEdit = type == 0 || type == 1;
        const uint16_t clicked = RawAt(live, x, y, z);
        const int cid = BlockId(clicked);
        const int ox = x + kFaceOffset[face][0], oy = y + kFaceOffset[face][1], oz = z + kFaceOffset[face][2];
        const auto get = [&](int a, int b, int c) { return RawAt(live, a, b, c); };
        // EntityPlayer.canPlayerEdit(pos, side, stack): adventure mode needs CanPlaceOn naming
        // the block the new one attaches to (pos.offset(side.getOpposite())).
        const auto mayEdit = [&](int px, int py, int pz, int side) {
            if (allowEdit) return true;
            if (type != 2) return false;
            const auto tag = java::SlotNbt(held);
            const java::Nbt* list = tag ? tag->Find("CanPlaceOn") : nullptr;
            if (!list || list->type != java::Nbt::List) return false;
            const std::string name = ShortName(JavaBlockName(live, px - kFaceOffset[side][0], py - kFaceOffset[side][1], pz - kFaceOffset[side][2]));
            for (const auto& e : list->list) if (e.type == java::Nbt::String && ShortName(e.s) == name) return true;
            return false;
        };
        // World.checkNoEntityCollision for a box (the local player included).
        const auto clear = [&](int px, int py, int pz, const BoxY& box, bool anyEntity) {
            const double x0 = px + box.minX, y0 = py + box.minY, z0 = pz + box.minZ, x1 = px + box.maxX, y1 = py + box.maxY, z1 = pz + box.maxZ;
            const auto hits = [&](double ax, double ay, double az, double bx, double by, double bz) {
                return bx > x0 && ax < x1 && by > y0 && ay < y1 && bz > z0 && az < z1;
            };
            const auto& st = player.State();
            const bool modern = live.ServerProtocol() == static_cast<int>(java::Version::Release1201);
            const double height = (modern || live.IsJava1122()) ? double(st.collisionHeight) : 1.8;
            const double radius = modern ? physics::java189::kHalfWidth : 0.3;
            if (hits(st.x - radius, st.y, st.z - radius, st.x + radius, st.y + height, st.z + radius))
                return false;

            if (view.entities)
                for (const entity::Entity& e : *view.entities) {
                    if (e.runtimeId == live.GetRuntimeId() || (!anyEntity && !Blocks(e))) continue;
                    const auto hb = entityRenderer.HitBox(e);
                    const double w = hb.first * 0.5;
                    if (hits(e.pos.x - w, e.pos.y, e.pos.z - w, e.pos.x + w, e.pos.y + hb.second, e.pos.z + w)) return false;
                }
            return true;
        };
        const auto place = [&](int px, int py, int pz, uint16_t state, const std::string& sound) {
            live.PredictJavaPlace(px, py, pz, state);
            if (!sound.empty())
                sounds.PlayBlockEvent(sound, "place", glm::dvec3(px + 0.5, py + 0.5, pz + 0.5));
            if (!creative)
                live.JavaAdjustHeld(-1, offhand);
        };
        const auto heldName = [&] { return offhand ? hudState.offhand.name : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)].name; };
        const int id = held.id;
        if (const int block = ItemBlockOf(id, live.IsJava1122())) {
            if (id == 425) {                                                       // ItemBanner
                if (face == 0 || !MaterialSolid(cid) || !mayEdit(ox, oy, oz, face)) return false;
                return CanPlaceAt(176, ox, oy, oz, face, get) && MaterialReplaceable(BlockId(get(ox, oy, oz)));
            }
            if (ItemSlab(id, live.IsJava1122())) {                                                        // ItemSlab
                if (held.count <= 0 || !mayEdit(ox, oy, oz, face)) return false;
                const bool top = (BlockMeta(clicked) & 8) != 0;
                const uint16_t dbl = static_cast<uint16_t>((ItemDoubleSlab(id) << 4) | (held.damage & 7));
                if (cid == id && (BlockMeta(clicked) & 7) == (held.damage & 7) && ((face == 1 && !top) || (face == 0 && top))) {
                    if (clear(x, y, z, BoxY{0, 0, 0, 1, 1, 1}, false)) place(x, y, z, dbl, heldName());
                    return true;
                }
                const uint16_t next = RawAt(live, ox, oy, oz);
                if (BlockId(next) == id && (BlockMeta(next) & 7) == (held.damage & 7)) {
                    if (clear(ox, oy, oz, BoxY{0, 0, 0, 1, 1, 1}, false)) place(ox, oy, oz, dbl, heldName());
                    return true;
                }
            }
            if (id == 78) {                                                        // ItemSnow: add a layer
                if (held.count <= 0 || !mayEdit(x, y, z, face)) return false;
                int sx = x, sy = y, sz = z;
                uint16_t st = clicked;
                if ((face != 1 || cid != 78) && !Replaceable(clicked, RawAt(live, x, y - 1, z))) { sx = ox; sy = oy; sz = oz; st = RawAt(live, sx, sy, sz); }
                if (BlockId(st) == 78 && BlockMeta(st) <= 6) {
                    const int layers = BlockMeta(st) + 2;
                    if (clear(sx, sy, sz, BoxY{0, 0, 0, 1, (layers - 1) * 0.125, 1}, false)) {
                        place(sx, sy, sz, static_cast<uint16_t>((78 << 4) | (layers - 1)), heldName());
                        return true;
                    }
                }
            }
            int px = x, py = y, pz = z, side = face;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) { px = ox; py = oy; pz = oz; }
            if (held.count <= 0 || !mayEdit(px, py, pz, side))
                return false;
            if (py == 255 && MaterialSolid(block))
                return false;
            if (!JavaCanBlockBePlaced(live, block, px, py, pz, side))
                return false;
            if (live.IsJava1122() && id >= 198 && id != 425) {
                const auto state = physics::java1122::NewPlacedState(id, held.damage, side, hy, player.JavaYaw(), clicked);
                if (state) place(px, py, pz, *state, heldName());
                return true;
            }
            place(px, py, pz, PlacedState(id, held.damage, side, hy, player.JavaYaw()), heldName());
            return true;
        }
        if (const int block = live.IsJava1122() && id == 435 ? 207 : ReedBlock(id)) {                                     // ItemReed / ItemRedstone
            int px = x, py = y, pz = z, side = face;
            if (cid == 78 && BlockMeta(clicked) < 1) side = 1;
            else if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) { px = ox; py = oy; pz = oz; }
            if (!mayEdit(px, py, pz, side) || held.count <= 0 || !JavaCanBlockBePlaced(live, block, px, py, pz, side))
                return false;
            uint16_t state = static_cast<uint16_t>(block << 4);
            if (block == 93 || block == 149)
                state |= static_cast<uint16_t>((HorizontalFacing(player.JavaYaw()) + 2) & 3);
            place(px, py, pz, state, {});
            return true;
        }
        switch (id) {
        case 324: case 330: case 427: case 428: case 429: case 430: case 431: { // ItemDoor
            if (face != 1) return false;
            int px = x, py = y, pz = z;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) py = y + 1;
            if (!mayEdit(px, py, pz, face)) return false;
            if (py >= 255 || !SolidTop(RawAt(live, px, py - 1, pz)) || !MaterialReplaceable(BlockId(RawAt(live, px, py, pz))) ||
                !MaterialReplaceable(BlockId(RawAt(live, px, py + 1, pz))))
                return false;
            const int block = id == 324 ? 64 : id == 330 ? 71 : 193 + (id - 427);
            const int lower = (HorizontalFacing(player.JavaYaw()) + 1) & 3;
            live.PredictJavaPlace(px, py, pz, static_cast<uint16_t>((block << 4) | lower));
            live.PredictJavaPlace(px, py + 1, pz, static_cast<uint16_t>((block << 4) | 8));
            if (!creative) live.JavaAdjustHeld(-1, offhand);
            return true;
        }
        case 355: return true;                                         // ItemBed: isRemote returns true
        case 323:                                                      // ItemSign
            if (face == 0 || !MaterialSolid(cid) || !mayEdit(ox, oy, oz, face)) return false;
            return CanPlaceAt(63, ox, oy, oz, face, get) && MaterialReplaceable(BlockId(get(ox, oy, oz)));
        case 397: {                                                    // ItemSkull
            if (face == 0) return false;
            int px = x, py = y, pz = z;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) {
                if (!MaterialSolid(cid)) return false;
                px = ox; py = oy; pz = oz;
            }
            if (!mayEdit(px, py, pz, face) || !MaterialReplaceable(BlockId(get(px, py, pz)))) return false;
            if (!creative) live.JavaAdjustHeld(-1, offhand);
            return true;
        }
        case 295: case 361: case 362: case 391: case 392: case 372: {  // ItemSeeds / ItemSeedFood
            const int soil = id == 372 ? 88 : 60;
            if (face != 1 || !mayEdit(ox, oy, oz, face) || cid != soil || RawAt(live, x, y + 1, z) != 0) return false;
            const int crop = id == 295 ? 59 : id == 361 ? 104 : id == 362 ? 105 : id == 391 ? 141 : id == 392 ? 142 : 115;
            place(x, y + 1, z, static_cast<uint16_t>(crop << 4), {});
            return true;
        }
        case 290: case 291: case 292: case 293: case 294: {            // ItemHoe
            if (!mayEdit(ox, oy, oz, face) || face == 0 || RawAt(live, x, y + 1, z) != 0) return false;
            const int m = BlockMeta(clicked);
            if (cid == 2 || (cid == 3 && m == 0)) { live.PredictJavaPlace(x, y, z, static_cast<uint16_t>(60 << 4)); return true; }
            if (cid == 3 && m == 1) { live.PredictJavaPlace(x, y, z, static_cast<uint16_t>(3 << 4)); return true; }
            return false;
        }
        case 351: {
            if (!mayEdit(ox, oy, oz, face)) return false;
            if (held.damage == 15) { // ItemDye.applyBonemeal: IGrowable.canGrow on the client
                const int m = BlockMeta(clicked);
                return cid == 2 || cid == 6 || cid == 39 || cid == 40 || (cid == 31 && m != 0) ||
                       (cid == 175 && (m & 8) == 0 && (m & 7) != 2 && (m & 7) != 3) ||
                       ((cid == 59 || cid == 141 || cid == 142 || cid == 104 || cid == 105) && m < 7) ||
                       (cid == 127 && (m >> 2) < 2);
            }
            if (held.damage == 3 && cid == 17 && (BlockMeta(clicked) & 3) == 3) { // cocoa on jungle logs
                if (face < 2) return false;
                if (RawAt(live, ox, oy, oz) == 0) {
                    static constexpr int kCocoaFacing[6] = {0, 0, 0, 2, 3, 1}; // facing of the log seen from the pod
                    place(ox, oy, oz, static_cast<uint16_t>((127 << 4) | kCocoaFacing[face]), {});
                }
                return true;
            }
            return false;
        }
        case 259:                                                      // ItemFlintAndSteel
            if (!mayEdit(ox, oy, oz, face)) return false;
            if (RawAt(live, ox, oy, oz) == 0) live.PredictJavaPlace(ox, oy, oz, static_cast<uint16_t>(51 << 4));
            return true;
        case 385: case 383: case 401: return true;                     // fire charge, spawn egg, firework (client)
        case 328: case 342: case 343: case 407: case 408: case 422:     // ItemMinecart on rails
            if (cid == 27 || cid == 28 || cid == 66 || cid == 157) { if (!creative) live.JavaAdjustHeld(-1, offhand); return true; }
            return false;
        case 416: {                                                    // ItemArmorStand
            if (face == 0) return false;
            int px = x, py = y, pz = z;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) { px = ox; py = oy; pz = oz; }
            if (!mayEdit(px, py, pz, face)) return false;
            const auto blocked = [&](uint16_t r) { return r != 0 && !Replaceable(r); };
            if (blocked(get(px, py, pz)) || blocked(get(px, py + 1, pz))) return false;
            if (!clear(px, py, pz, BoxY{0, 0, 0, 1, 2, 1}, true)) return false; // getEntitiesWithinAABBExcludingEntity
            if (!creative) live.JavaAdjustHeld(-1, offhand);
            return true;
        }
        case 321: case 389: return face >= 2 && mayEdit(ox, oy, oz, face); // ItemHangingEntity
        case 420: return interact::Fence(cid);                                  // ItemLead on any BlockFence
        case 381: return mayEdit(ox, oy, oz, face) && cid == 120 && (BlockMeta(clicked) & 4) == 0;
        default:
            if (id >= 2256 && id <= 2267) return cid == 84 && (BlockMeta(clicked) & 1) == 0; // ItemRecord
            return false;
        }
    }

    // PlayerControllerMP.onPlayerRightClick.
    bool Player::JavaRightClickBlock(GameSession& live, const java::Slot& held, int x, int y, int z, int face, float hx,
                                     float hy, float hz, bool offhand) {
        if (!BorderContains(live, x, z))
            return false;
        const int type = live.GameType();
        const bool spectator = type == 6, allowEdit = type == 0 || type == 1;
        bool activated = false;
        if (!spectator) {
            const uint16_t raw = RawAt(live, x, y, z);
            BlockEntity be;
            const bool tile = live.BlockEntities().Get(x, y, z, be);
            bool potEmpty = true;
            if (tile) { // TileEntityFlowerPot.getFlowerPotItem
                json::Value nbt; std::string error;
                if (json::Value::Parse(be.nbt, nbt, error))
                    if (const auto* item = nbt.Find("Item"))
                        potEmpty = (item->IsString() && (item->string.empty() || item->string == "minecraft:air")) ||
                                   (item->IsNumber() && item->number == 0);
            }
            const bool bothHands = live.IsJava1122() || live.ServerProtocol() == 763;
            const bool emptyHands =
                bothHands ? java::Empty(live.JavaHeldStack()) && java::Empty(live.JavaInventoryStack(45))
                          : java::Empty(held);
            const bool shulkerBox = live.IsJava1122() && BlockId(raw) >= 219 && BlockId(raw) <= 234;
            if ((!player.Sneaking() || emptyHands) &&
                (shulkerBox ||
                 BlockActivates(raw, held.id, held.damage, allowEdit, type == 1, tile, potEmpty))) {
                activated = true;
                if (BlockId(raw) == 137)
                    live.JavaOpenCommandBlock(x, y, z); // CommandBlockLogic.tryOpenEditCommandBlock
            }
            if (!activated && !java::Empty(held) && ItemBlockOf(held.id, live.IsJava1122()) && !JavaCanPlaceItemBlock(live, held, x, y, z, face))
                return false;
        }
        if (!live.SendJavaBlockPlacement(x, y, z, face, hx, hy, hz, offhand))
            return false;
        if (!activated && !spectator) {
            if (java::Empty(held))
                return false;
            return JavaItemOnUse(live, held, x, y, z, face, hx, hy, hz, offhand);
        }
        return true;
    }

    // PlayerControllerMP.sendUseItem with Item.onItemRightClick on the client.
    bool Player::JavaUseHeld1201(GameSession& live, const java::Slot& held, bool offhand) {
        const auto& state = player.State();
        const java::PositionLook pose{{state.x, state.y, state.z}, player.JavaYaw(), player.JavaPitch()};
        if (!live.SendJavaUseItem(offhand, pose))
            return false;

        const auto name = java::v763::SlotName(held);
        if (live.ItemUseOnCooldown(name))
            return false;

        java::v763::UseContext context;
        const auto vitals = live.GetVitals();
        if (vitals.known)
            context.hunger = static_cast<int>(vitals.hunger);

        context.invulnerable = live.JavaInvulnerable();
        context.creative = live.GameType() == 1;
        context.gliding = state.gliding;
        if (name == "minecraft:trident")
            context.wet = state.inWater || RainingOnPlayer(live);

        if (name == "minecraft:bow" || name == "minecraft:crossbow") {
            for (int index = 9; index <= 45; ++index) {
                const auto stack = live.JavaInventoryStack(index);
                if (java::Empty(stack))
                    continue;

                const auto ammo = java::v763::SlotName(stack);
                if (ammo == "minecraft:arrow" || ammo == "minecraft:spectral_arrow" ||
                    ammo == "minecraft:tipped_arrow") {
                    context.arrows = true;
                    break;
                }
            }

            const auto otherHand = offhand ? live.JavaHeldStack() : live.JavaInventoryStack(45);
            context.heldRocket =
                !java::Empty(otherHand) && java::v763::SlotName(otherHand) == "minecraft:firework_rocket";
        }

        using java::v763::UseResult;
        const auto action = java::v763::UseInAir(name, java::v763::DescribeItem(held), context);
        switch (action) {
        case UseResult::Pass:
            return false;

        case UseResult::Start: {
            offhandUse = offhand;
            live.SetUseOffhand(offhand);
            const auto& hud =
                offhand ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
            BeginHeldItemUse(hud, live);
            return true;
        }

        case UseResult::Throw:
            if (!context.creative)
                live.JavaAdjustHeld(-1, offhand);

            [[fallthrough]];

        case UseResult::Swing:
            if (name == "minecraft:writable_book" && !offhand)
                live.OpenHeldBook();

            JavaSwing(live, offhand);
            return true;

        case UseResult::Consume:
            return true;
        }

        return false;
    }

    bool Player::JavaUseHeld(GameSession& live, const java::Slot& held, bool offhand) {
        if (live.GameType() == 6)
            return false;
        if (live.ServerProtocol() == 763)
            return JavaUseHeld1201(live, held, offhand);

        const bool modern = live.IsJava1122();
        const auto& hud = offhand ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];

        if (!live.SendJavaUseItem(offhand))
            return false;
        if (live.IsJava1122() && live.ItemUseOnCooldown(hud.name))
            return false;
        const bool creative = live.GameType() == 1;
        bool arrow = false;
        for (int i = 9; i < (modern ? 46 : 45) && !arrow; ++i) {
            const int id = live.JavaInventoryStack(i).id;
            arrow = id == 262 || (modern && (id == 439 || id == 440));
        }
        const auto vitals = live.GetVitals();
        const int hunger = vitals.known ? static_cast<int>(vitals.hunger) : 20;
        const bool starts = modern ? physics::java1122::StartsUsing(held.id, hunger, live.JavaInvulnerable(), creative, arrow)
                                   : StartsUsing(held.id, held.damage, hunger, live.JavaInvulnerable(), creative, arrow);
        if (starts) {
            offhandUse = offhand;
            live.SetUseOffhand(offhand);
            BeginHeldItemUse(hud, live);
        }
        if (modern ? physics::java1122::ThrowsOnClient(held.id, creative)
                   : ThrowsOnClient(held.id, held.damage, creative))
            live.JavaAdjustHeld(-1, offhand);
        if (held.id == 346)
            JavaSwing(live, offhand); // ItemFishingRod.onItemRightClick swings after casting or reeling.
        if (held.id == 386 && !offhand)
            live.OpenHeldBook(); // ItemWritableBook: EntityPlayerSP.displayGUIBook
        return !modern || starts || physics::java1122::AirUseSucceeds(held.id, live.ServerGliding());
    }

    // Minecraft.rightClickMouse.
    void Player::JavaRightClickMouse(GameSession& live) {
        if (javaCtl.hitting)
            return;
        javaCtl.rightClickDelay = 4;
        const bool modern = live.IsJava1122() || live.ServerProtocol() == 763;
        for (int hand = 0; hand < (modern ? 2 : 1); ++hand) {
            const bool offhand = hand != 0;
            bool useItem = true;
            const java::Slot held = offhand ? live.JavaInventoryStack(45) : live.JavaHeldStack();
            const int type = live.GameType();
            if (aimHit.kind == AimHit::Kind::Entity) {
                entity::Entity target;
                if (live.Entities().Find(aimHit.entity, target) &&
                    !dispatchModInteract(abi::InteractKind::InteractEntity, 0, 0, 0, 0, aimHit.entity)) {
                    live.SendJavaInteractAt(aimHit.entity, static_cast<float>(aimHit.point.x - target.pos.x),
                                            static_cast<float>(aimHit.point.y - target.pos.y),
                                            static_cast<float>(aimHit.point.z - target.pos.z), offhand);
                    // EntityArmorStand.interactAt succeeds on the client unless it is a marker.
                    if (type != 6 && target.type == "minecraft:armor_stand" && target.boxWidth > 0.0f) {
                        useItem = false;
                    } else {
                        live.SendJavaInteract(aimHit.entity, offhand);
                        if (type == 1 && target.type == "minecraft:minecart" && target.variant == 6)
                            live.JavaOpenCommandMinecart(aimHit.entity); // EntityMinecartCommandBlock.interactFirst
                        const auto& hud = offhand ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
                        if (type != 6 &&
                            InteractSucceeds(target.type, target.isPlayer, (target.flags & entity::flag::Baby) != 0,
                                             player.Sneaking(), target.variant, held.id, !hud.customName.empty(), false))
                            useItem = false;
                    }
                }
            } else if (aimHit.kind == AimHit::Kind::Block) {
                const int x = aimHit.bx, y = aimHit.by, z = aimHit.bz, face = std::clamp(aimHit.face, 0, 5);
                if (RawAt(live, x, y, z) != 0 &&
                    !dispatchModInteract(abi::InteractKind::UseOnBlock, x, y, z, face, 0)) {
                    const float hx = static_cast<float>(aimHit.point.x - x), hy = static_cast<float>(aimHit.point.y - y),
                                hz = static_cast<float>(aimHit.point.z - z);
                    if (JavaRightClickBlock(live, held, x, y, z, face, hx, hy, hz, offhand)) {
                        useItem = false;
                        JavaSwing(live, offhand);
                    }
                    if (!modern && java::Empty(held))
                        return;
                }
            }
            if (!useItem)
                return;
            const java::Slot current = offhand ? live.JavaInventoryStack(45) : live.JavaHeldStack();
            if (!java::Empty(current) && !dispatchModInteract(abi::InteractKind::UseItem, 0, 0, 0, 0, 0) &&
                JavaUseHeld(live, current, offhand))
                return;
        }
    }

    void Player::UpdateJavaInput(GameSession& live) {
        heldDestroy.Reset();
        heldBuild.Stop();
        if (aimHit.kind == AimHit::Kind::Block)
            live.SetJavaLookBlock(std::array<int, 3>{aimHit.bx, aimHit.by, aimHit.bz});
        else
            live.SetJavaLookBlock(std::nullopt);
        const auto queue = [](int& n) { n = std::min(n + 1, 8); };
        if (inputManager.Pressed(Action::Attack)) queue(javaCtl.attackPresses);
        if (inputManager.Pressed(Action::Use)) queue(javaCtl.usePresses);
        if (inputManager.Pressed(Action::PickBlock)) queue(javaCtl.pickPresses);
        const bool hasOffhand = live.IsJava1122() || live.ServerProtocol() == 763;
        if (hasOffhand && inputManager.Pressed(Action::SwapOffhand))
            queue(javaCtl.swapPresses);

        if (inputManager.Pressed(Action::Drop)) {
            queue(javaCtl.dropPresses);
            javaCtl.dropAll = inputManager.IsDown(Action::Sprint);
        }
        live.SetUseOffhand(hasOffhand && usingItem && useItemOffhand);
    }

    // Item use state outside the click handlers: EntityPlayer clears the use when the held
    // stack changes, and entity status 9 from the server finishes it without a release.
    void Player::UpdateJavaItemUse(GameSession& live) {
        offhandUse = (live.IsJava1122() || live.ServerProtocol() == 763) && usingItem && useItemOffhand;
        live.SetUseOffhand(offhandUse);
        const auto& held = offhandUse ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        if (offhandUse)
            useItemSlot = hudState.selectedSlot; // Hotbar selection does not replace the active offhand.
        ReconcileHeldItemUse(held);
        offhandUse = false;
        if (live.TakeServerStoppedUsingItem() && usingItem)
            StopHeldItemUse();
        UpdateHeldItemMovement(usingItem, held.name, live);
    }

    // The input part of Minecraft.runTick for a Java session; runs before the player's tick.
    void Player::TickJavaInput(GameSession& live) {
        if (javaCtl.rightClickDelay > 0)
            --javaCtl.rightClickDelay;
        const bool focused = input.Captured() && !input.TextMode() && !replayPlaying();
        if (!focused) {
            // A screen without user input skips the whole block, mining state included.
            javaCtl.leftClickCounter = 10000;
            javaCtl.attackPresses = javaCtl.usePresses = javaCtl.pickPresses = javaCtl.dropPresses = javaCtl.swapPresses = 0;
            return;
        }
        if (javaCtl.leftClickCounter > 0)
            --javaCtl.leftClickCounter;
        for (; javaCtl.swapPresses > 0; --javaCtl.swapPresses)
            if ((live.IsJava1122() || live.ServerProtocol() == 763) && live.GameType() != 6)
                live.SwapOffhand();
        for (; javaCtl.dropPresses > 0; --javaCtl.dropPresses)
            if (live.GameType() != 6)
                live.SendDropSelected(javaCtl.dropAll ? 0 : 1);
        const bool useDown = inputManager.IsDown(Action::Use);
        if (usingItem) {
            if (!useDown) {
                const float eye[3] = {camera.x, camera.y, camera.z};
                ReleaseHeldItem(&live, (live.IsJava1122() || live.ServerProtocol() == 763) && useItemOffhand ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)], eye);
            }
            javaCtl.attackPresses = javaCtl.usePresses = javaCtl.pickPresses = 0;
        } else {
            for (; javaCtl.attackPresses > 0; --javaCtl.attackPresses)
                JavaClickMouse(live);
            for (; javaCtl.usePresses > 0; --javaCtl.usePresses)
                JavaRightClickMouse(live);
            for (; javaCtl.pickPresses > 0; --javaCtl.pickPresses) {
                if (aimHit.kind == AimHit::Kind::Block)
                    live.SendPickBlock(aimHit.bx, aimHit.by, aimHit.bz);
                else if (aimHit.kind == AimHit::Kind::Entity)
                    live.SendPickEntity(aimHit.entity);
            }
        }
        if (useDown && javaCtl.rightClickDelay == 0 && !usingItem)
            JavaRightClickMouse(live);
        JavaSendClickBlockToController(live, inputManager.IsDown(Action::Attack));
    }
}
