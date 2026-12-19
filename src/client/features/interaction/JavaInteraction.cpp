// Java 1.8.9 click handling: Minecraft.clickMouse, rightClickMouse, middleClickMouse and
// sendClickBlockToController, with PlayerControllerMP's block-breaking state machine. Key
// presses are queued per frame and consumed in the game tick, as KeyBinding.isPressed is in
// Minecraft.runTick, so the packets of one tick keep the reference order: dig, use and
// swing packets precede the tick's C03 movement packet.
#include "client/features/interaction/JavaTargeting.hpp"
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"
#include "world/movement/java/1.8.9/Interaction.hpp"
#include "world/movement/java/1.8.9/Mining.hpp"
#include "world/movement/java/1.12.2/Interaction.hpp"
#include "world/movement/java/1.12.2/Mining.hpp"
#include "world/movement/java/1.12.2/Physics.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/1.20.1/Java1201Play.hpp"
#include "util/java/1.20.1/Java1201Traits.hpp"
#include "util/JsonValue.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::interaction {
    using namespace targeting;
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
                    candidate.runtimeId == target.runtimeId ||
                    candidate.runtimeId == live.Movement().RuntimeId())
                    continue;

                const bool living = candidate.isPlayer || candidate.health >= 0 ||
                                    candidate.attributes.contains("minecraft:health") ||
                                    candidate.type == "minecraft:armor_stand";
                if (!living || candidate.boxWidth <= 0 || candidate.boxHeight <= 0)
                    continue;

                if (!physics::java1201::WithinSweep(state, primary, CombatBox(candidate)))
                    continue;

                if (!live.javaWorld.Allied(candidate.isPlayer ? candidate.name : candidate.uuid))
                    PredictImpulse(live, candidate, state.yaw, 0, true);
            }
        }

    }

    namespace targeting {
        bool BorderContains(GameSession& live, int x, int z) {
            const auto b = live.javaWorld.Border();
            if (!b.active)
                return true;
            // WorldBorder.contains(BlockPos)
            return static_cast<double>(x + 1) > b.minX && (static_cast<double>(x) < b.maxX) &&
                   (static_cast<double>(z + 1) > b.minZ) && static_cast<double>(z) < b.maxZ;
        }
        uint16_t RawAt(GameSession& live, int x, int y, int z) {
            if (y < (live.ServerProtocol() == 763 ? -64 : 0) ||
                y > (live.ServerProtocol() == 763 ? 319 : 255))
                return 0;
            return live.NetLevel().GetJavaBlock(x, y, z).value_or(0);
        }
    }
    namespace {
        using namespace physics::java189;
        using namespace physics::java189::interact;

        bool Sword(int id) {
            return id == 267 || id == 268 || id == 272 || id == 276 || id == 283;
        }
    }
    void Player::JavaSwing(GameSession& live, bool offhand) {
        // EntityPlayerSP.swingItem: the animation may already be running, C0A is always sent.
        if (offhand && (live.IsJava1122() || live.ServerProtocol() == 763))
            handRenderer.SwingOffhand();
        else
            SwingHand();

        live.javaPlayer.SendSwing(offhand);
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
            if (id == 32)
                c.efficiency = std::max(c.efficiency, level);
        for (const auto& [id, level] : hudState.armorItems[0].enchants)
            if (id == 6 && level > 0)
                c.aquaAffinity = true;
        for (const auto& fx : live.GetEffects()) {
            if (fx.id == 3)
                c.haste = std::max(c.haste, fx.amplifier + 1);
            if (fx.id == 4)
                c.fatigue = std::max(c.fatigue, fx.amplifier + 1);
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

                return live.javaWorld.MiningProgress(wire, c);
            }
        }

        const double eye =
            state.y + (live.IsJava1122()
                           ? physics::java1122::EyeHeight(state, player.Sneaking(), live.Player().Sleeping(),
                                                          state.gliding)
                           : (player.Sneaking() ? kSneakEyeHeight : kEyeHeight));
        const int ey = Floor(eye);
        c.headInWater = EyeInWater(RawAt(live, Floor(state.x), ey, Floor(state.z)), eye - ey);
        const auto data = destroy::Lookup(name);
        MiningTool fallback = MiningTool::None;
        switch (data.tool) {
        case 1:
            fallback = MiningTool::Pickaxe;
            break;
        case 2:
            fallback = MiningTool::Axe;
            break;
        case 3:
            fallback = MiningTool::Shovel;
            break;
        case 5:
            fallback = MiningTool::Shears;
            break;
        case 6:
            fallback = MiningTool::Sword;
            break;
        default:
            break;
        }
        const MiningBlock provisional{data.hardness, fallback, data.harvestLevel};
        return MiningProgress(raw,
                              live.IsJava1122() ? physics::java1122::MiningProfile(raw, provisional)
                                                : MiningProfile(raw, provisional),
                              c);
    }

    // PlayerControllerMP.isHittingPosition: same block and the same held item (metadata is
    // ignored for damageable items).
    bool Player::JavaHittingPosition(GameSession& live, int x, int y, int z) const {
        const java::Slot held = live.javaInventory.HeldStack();
        const auto& was = javaCtl.item;
        bool same = java::Empty(was) && java::Empty(held);
        if (!java::Empty(was) && !java::Empty(held))
            same = held.id == was.id && java::SameTag(held, was) &&
                   (java::Damageable(held.id) || held.damage == was.damage);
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
        if (name.starts_with("minecraft:"))
            name.erase(0, 10);
        return std::ranges::any_of(held.canDestroy, [&](std::string n) {
            if (n.starts_with("minecraft:"))
                n.erase(0, 10);
            return n == name;
        });
    }

    // PlayerControllerMP.onPlayerDestroyBlock.
    bool Player::JavaDestroyBlock(GameSession& live, int x, int y, int z) {
        const int type = live.GameType();
        if (type == 1 && Sword(live.javaInventory.HeldStack().id))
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
            live.javaWorld.PredictBreak(fx, fy, fz);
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
            live.javaPlayer.SendDigging(0, x, y, z, face);
            JavaClickBlockCreative(live, x, y, z, face);
            javaCtl.hitDelay = 5;
        } else if (!javaCtl.hitting || !JavaHittingPosition(live, x, y, z)) {
            if (javaCtl.hitting)
                live.javaPlayer.SendDigging(1, javaCtl.x, javaCtl.y, javaCtl.z, face);
            live.javaPlayer.SendDigging(0, x, y, z, face);
            const bool solid = raw != 0;
            if (solid && JavaRelativeHardness(live, x, y, z, raw) >= 1.0f) {
                JavaDestroyBlock(live, x, y, z);
            } else {
                javaCtl.hitting = true;
                javaCtl.x = x;
                javaCtl.y = y;
                javaCtl.z = z;
                javaCtl.item = live.javaInventory.HeldStack();
                javaCtl.damage = 0.0f;
                javaCtl.stepSound = 0.0f;
                localCrack.active = false;
            }
        }
        return true;
    }

    // PlayerControllerMP.onPlayerDamageBlock.
    bool Player::JavaDamageBlock(GameSession& live, int x, int y, int z, int face) {
        live.javaPlayer.SyncHeldItem();
        if (javaCtl.hitDelay > 0) {
            --javaCtl.hitDelay;
            return true;
        }
        if (live.GameType() == 1 && BorderContains(live, x, z)) {
            javaCtl.hitDelay = 5;
            live.javaPlayer.SendDigging(0, x, y, z, face);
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
            live.javaPlayer.SendDigging(2, x, y, z, face);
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
        live.javaPlayer.SendDigging(1, javaCtl.x, javaCtl.y, javaCtl.z, 0);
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
        const auto held = live.javaInventory.HeldStack();
        const auto item = held.id == 403 ? java::v763::ItemDetails{} : java::v763::DescribeItem(held);
        physics::java1201::AttackInput input;
        input.charged = charged;
        input.sprinting = player.Sprinting();
        input.speed = live.javaPlayer.MovementSpeed();
        input.riding = live.Movement().RidingUid() != 0;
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

    void Player::JavaAttackLegacy(GameSession& live, const entity::Entity& target, bool charged) {
        const bool r1122 = live.IsJava1122();
        const ui::HudItem& held = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        int knockbackLevel = 0, sharpness = 0;
        for (const auto& [id, level] : held.enchants) {
            if (id == 19)
                knockbackLevel += level;
            if (id == 16)
                sharpness = level;
        }
        bool blind = false;
        for (const auto& effect : live.GetEffects())
            if (effect.id == 15)
                blind = true;
        const auto& state = player.State();
        const bool riding = live.Movement().RidingUid() != 0;

        if (r1122) {
            // Identical rules to 1.20.1: charged (> 0.9) sprint knockback, crits that a
            // sprint cancels, and the stationary sword sweep.
            physics::java1201::AttackInput input;
            input.charged = charged;
            input.sprinting = player.Sprinting();
            input.speed = live.javaPlayer.MovementSpeed();
            input.riding = riding;
            input.blind = blind;
            input.sword = held.name.ends_with("_sword");
            input.knockback = std::clamp(knockbackLevel, 0, 255);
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
            if (sharpness > 0)
                particles.AddJavaCrit(target.runtimeId, target.pos, target.boxWidth, target.boxHeight, true);
            return;
        }

        // 1.8.9: attackEntityFrom only succeeds on the client for other players and a few
        // objects. Sprinting always adds a knockback level and does not cancel crits.
        if (!AttackKnocksBack(target.type, target.isPlayer))
            return;
        const int knockback = knockbackLevel + (player.Sprinting() ? 1 : 0);
        if (knockback > 0)
            player.JavaAttackKnockback(live);
        const bool critical = target.isPlayer && state.fallDistance > 0 && !state.onGround &&
                              !state.onClimbable && !state.inWater && !blind && !riding;
        if (critical)
            particles.AddJavaCrit(target.runtimeId, target.pos, target.boxWidth, target.boxHeight, false);
        if (sharpness > 0)
            particles.AddJavaCrit(target.runtimeId, target.pos, target.boxWidth, target.boxHeight, true);
    }

    // Minecraft.clickMouse.
    void Player::JavaClickMouse(GameSession& live) {
        if (javaCtl.leftClickCounter > 0)
            return;
        const auto& held = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        const bool spear = !held.Empty() && held.name.ends_with("_spear");
        if (spear && (usingItem || handRenderer.SpearJabActive() ||
                      (live.IsJavaModernCombat() && live.javaPlayer.AttackStrength(1.0f) < 1.0f)))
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
            live.javaPlayer.SendAttack(aimHit.entity);
            if (spear)
                handRenderer.SpearJab(held.name);

            const bool strong = live.javaPlayer.SprintAttackBonus();
            // PlayerControllerMP.attackEntity / MultiPlayerGameMode.attack reset the
            // cooldown only outside spectator mode.
            if (live.GameType() != 6)
                live.javaPlayer.ResetAttackCooldown();
            if (modern) {
                if (known && live.GameType() != 6)
                    JavaAttack1201(live, target, strong);

                JavaSwing(live);
                return;
            }

            // attackTargetEntityWithCurrentItem runs on the client outside spectator mode.
            if (known && live.GameType() != 6)
                JavaAttackLegacy(live, target, strong);
            if (live.IsJava1122())
                JavaSwing(live);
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
            live.javaPlayer.ResetAttackCooldown();
            if (spear)
                handRenderer.SpearJab(held.name);
            JavaSwing(live);
        }
    }

    void Player::UpdateJavaInput(GameSession& live) {
        heldDestroy.Reset();
        heldBuild.Stop();
        if (aimHit.kind == AimHit::Kind::Block)
            live.javaPlayer.SetLookBlock(std::array<int, 3>{aimHit.bx, aimHit.by, aimHit.bz});
        else
            live.javaPlayer.SetLookBlock(std::nullopt);
        const auto queue = [](int& n) {
            n = std::min(n + 1, 8);
        };
        if (inputManager.Pressed(Action::Attack))
            queue(javaCtl.attackPresses);
        if (inputManager.Pressed(Action::Use))
            queue(javaCtl.usePresses);
        if (inputManager.Pressed(Action::PickBlock))
            queue(javaCtl.pickPresses);
        const bool hasOffhand = live.IsJava1122() || live.ServerProtocol() == 763;
        if (hasOffhand && inputManager.Pressed(Action::SwapOffhand))
            queue(javaCtl.swapPresses);

        if (inputManager.Pressed(Action::Drop)) {
            queue(javaCtl.dropPresses);
            javaCtl.dropAll = inputManager.PressedWithControl(Action::Drop);
        }
        live.SetUseOffhand(hasOffhand && usingItem && useItemOffhand);
    }

    // Item use state outside the click handlers: EntityPlayer clears the use when the held
    // stack changes, and entity status 9 from the server finishes it without a release.
    void Player::UpdateJavaItemUse(GameSession& live) {
        offhandUse = (live.IsJava1122() || live.ServerProtocol() == 763) && usingItem && useItemOffhand;
        live.SetUseOffhand(offhandUse);
        const auto& held =
            offhandUse ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        if (offhandUse)
            useItemSlot = hudState.selectedSlot; // Hotbar selection does not replace the active offhand.
        ReconcileHeldItemUse(held);
        offhandUse = false;
        if (live.TakeServerStoppedUsingItem() && usingItem)
            StopHeldItemUse();
        UpdateHeldItemMovement(usingItem, held.name, live);
    }

    void Player::TickJavaBrush(GameSession& live) {
        const auto elapsed = player.TickCount() - useStartTick;
        if (aimHit.kind != AimHit::Kind::Block || elapsed > static_cast<uint64_t>(useDuration)) {
            StopHeldItemUse();
            live.SetUseOffhand(false);
            return;
        }

        const int x = aimHit.bx;
        const int y = aimHit.by;
        const int z = aimHit.bz;
        const auto states = live.NetLevel().JavaStatesSnapshot(x >> 4, z >> 4);
        if (!states)
            return;

        const auto name = java::v763::BlockName(states->WireState(x, y, z));
        const auto sound = java::v763::BrushSound(name, elapsed);
        if (sound.empty())
            return;

        sounds.PlayNamed(std::string(sound), {x + 0.5, y + 0.5, z + 0.5}, 1.0f, 1.0f);
        const auto id = live.NetLevel().GetBlock(x, y, z);
        if (id)
            particles.Crack(x, y, z, aimHit.face, id);
    }

    // The input part of Minecraft.runTick for a Java session; runs before the player's tick.
    void Player::TickJavaInput(GameSession& live) {
        if (javaCtl.rightClickDelay > 0)
            --javaCtl.rightClickDelay;
        const bool focused = input.Captured() && !input.TextMode() && !replayPlaying();
        if (!focused) {
            // A screen without user input skips the whole block, mining state included.
            javaCtl.leftClickCounter = 10000;
            javaCtl.attackPresses = javaCtl.usePresses = javaCtl.pickPresses = javaCtl.dropPresses =
                javaCtl.swapPresses = 0;
            return;
        }
        if (javaCtl.leftClickCounter > 0)
            --javaCtl.leftClickCounter;
        for (; javaCtl.swapPresses > 0; --javaCtl.swapPresses)
            if ((live.IsJava1122() || live.ServerProtocol() == 763) && live.GameType() != 6)
                live.Inventory().SwapOffhand();
        for (; javaCtl.dropPresses > 0; --javaCtl.dropPresses)
            if (live.GameType() != 6)
                live.Actions().DropSelected(javaCtl.dropAll ? 0 : 1);
        const bool useDown = inputManager.IsDown(Action::Use);
        if (usingItem) {
            if (!useDown) {
                const float eye[3] = {camera.x, camera.y, camera.z};
                ReleaseHeldItem(&live,
                                (live.IsJava1122() || live.ServerProtocol() == 763) && useItemOffhand
                                    ? hudState.offhand
                                    : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)],
                                eye);
            }
            javaCtl.attackPresses = javaCtl.usePresses = javaCtl.pickPresses = 0;
        } else {
            for (; javaCtl.attackPresses > 0; --javaCtl.attackPresses)
                JavaClickMouse(live);
            for (; javaCtl.usePresses > 0; --javaCtl.usePresses)
                JavaRightClickMouse(live);
            for (; javaCtl.pickPresses > 0; --javaCtl.pickPresses) {
                if (aimHit.kind == AimHit::Kind::Block)
                    live.Actions().SendPickBlock(aimHit.bx, aimHit.by, aimHit.bz);
                else if (aimHit.kind == AimHit::Kind::Entity)
                    live.Actions().SendPickEntity(aimHit.entity);
            }
        }
        if (useDown && javaCtl.rightClickDelay == 0 && !usingItem)
            JavaRightClickMouse(live);
        JavaSendClickBlockToController(live, inputManager.IsDown(Action::Attack));

        if (usingItem && live.ServerProtocol() == 763 && useItemName == "minecraft:brush")
            TickJavaBrush(live);
    }
}
