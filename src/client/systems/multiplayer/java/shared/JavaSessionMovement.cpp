#include "client/systems/multiplayer/GameSession.hpp"
#include "network/JavaMovement.hpp"
#include "network/Java1201.hpp"
#include "world/movement/Java1201Physics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>

namespace perlin {
    bool GameSession::SendJavaAbilities(bool fly) {
        const bool next = fly && mayFly;
        java::Writer p;
        p.U8((javaInvulnerable ? 1 : 0) | (next ? 2 : 0) | (mayFly ? 4 : 0) | (instabuild ? 8 : 0));
        p.F32(flySpeed);
        p.F32(walkSpeed);
        if (!SendJava(0x13, p))
            return false;
        isFlying = next;
        ++abilitiesSeq;
        return true;
    }
    // EntityPlayerSP.onUpdate (bew.t_). Riding players send C05 and C0C only. Walking
    // players send sprint then sneak transitions, then (only while they are the camera
    // entity) the C03 family chosen by onUpdateWalkingPlayer. Abilities are sent from
    // onLivingUpdate, which runs before either.
    bool GameSession::SendJavaMove(const movement::MoveInput& input) {
        if (!Initialized())
            return false;
        java::PositionLook next;
        next.position = input.javaPosition.value_or(
            std::array<double, 3>{input.position[0], input.position[1], input.position[2]});
        next.yaw = input.yaw;
        next.pitch = input.pitch;
        // Java does not serialize AuthInput eye position, delta, or Bedrock yaw bounds.
        if (!java::ValidPositionLook(next) ||
            (input.javaRiding && (!std::isfinite(input.javaStrafe) || !std::isfinite(input.javaForward))))
            return false;
        const auto has = [&](uint32_t flag) {
            return std::ranges::find(input.flags, flag) != input.flags.end();
        };
        if (has(InputFlag::StartFlying) || has(InputFlag::StopFlying)) {
            if (!SendJavaAbilities(has(InputFlag::StartFlying)))
                return false;
        }
        // The client's own position is what relative S08 teleports are added to.
        javaPosition = next.position;
        javaEyeHeight = input.eyeHeight;
        if (javaModern)
            javaCollisionPose = input.javaCollisionPose;

        SetPose(input.position[0], input.position[1], input.position[2], input.yaw, input.pitch);
        pose.onGround = input.onGround;
        if (input.javaRiding) {
            const auto& vehicle = input.javaVehicle;
            const bool controlled =
                vehicle && ridingDriver.load() && uint64_t(ridingUid.load()) == vehicle->runtime;
            bool sendBoat = false;
            if (controlled && javaModern) {
                entity::Entity current;
                sendBoat = entities.Find(vehicle->runtime, current) &&
                           current.spawnSerial == vehicle->spawnSerial &&
                           current.javaVehicleCorrectionSerial == vehicle->correctionSerial;
            }

            if (sendBoat || (controlled && IsJava1122())) {
                if (!java::ValidPositionLook({vehicle->position, vehicle->yaw, vehicle->pitch}))
                    return false;

                if (sendBoat) {
                    java::Writer paddles;
                    java::v763::WritePaddles(paddles, vehicle->paddles);
                    if (!JavaTransport()->Send(0x19, paddles.bytes))
                        return false;
                } else if (!SendJava1122(
                               java::v1122::BoatPaddles(vehicle->paddles[0], vehicle->paddles[1]))) {
                    return false;
                }
            }

            java::Writer look;
            java::WriteLook(look, next.yaw, next.pitch, input.onGround);
            if (!SendJava(0x05, look))
                return false;
            java::Writer steer;
            java::WriteSteer(steer, input.javaStrafe, input.javaForward, input.javaJump, input.javaSneak);
            if (!SendJava(0x0c, steer))
                return false;

            if (sendBoat) {
                java::Writer position;
                java::v763::WriteVehicle(position, {vehicle->position, vehicle->yaw, vehicle->pitch});
                if (!JavaTransport()->Send(0x18, position.bytes))
                    return false;
            } else if (controlled && IsJava1122()) {
                if (!SendJava1122(
                        java::v1122::VehiclePosition({vehicle->position, vehicle->yaw, vehicle->pitch})))
                    return false;
            }

            ++authTick;
            ++movePacketsSent;
            return true;
        }
        auto action = [&](uint32_t kind) {
            java::Writer p;
            p.Var(static_cast<uint32_t>(runtimeId));
            p.Var(kind);
            p.Var(0);
            return SendJava(0x0b, p);
        };
        const bool sprint = has(20) || has(25), sneak = has(8) || has(27);
        if (sprint != javaSentSprint) {
            if (!action(sprint ? 3 : 4))
                return false;
            javaSentSprint = sprint;
        }
        if (sneak != javaSentSneak) {
            if (!action(sneak ? 0 : 1))
                return false;
            javaSentSneak = sneak;
        }
        if (javaCameraEntity.load())
            return true; // isCurrentViewEntity() is false while spectating another entity.
        bool emitted = false;
        if (!javaSession || !javaSession->SendMovement(next, input.onGround, emitted))
            return false;
        if (emitted)
            ++movePacketsSent;
        ++authTick;
        if (input.hasBlockAction)
            SendJavaDig(input.blockAction.action, input.blockAction.x, input.blockAction.y,
                        input.blockAction.z, input.blockAction.face);
        return true;
    }
    // Bedrock-style break actions used by shared code paths: start, abort and finish.
    bool GameSession::SendJavaDig(uint32_t action, int x, int y, int z, int face) {
        if (action == 18 || action == 26 || action == 27)
            return true;
        if (action > 2)
            return false;
        return SendJavaDigging(static_cast<int>(action), x, y, z, face);
    }
    bool GameSession::SendJavaDigging(int action, int x, int y, int z, int face) {
        if (action < 0 || action > ((IsJava1122() || javaModern) ? 6 : 5) || face < 0 || face > 5)
            return false;
        java::Writer p;
        p.U8(static_cast<uint8_t>(action));
        p.Position(x, y, z);
        p.U8(static_cast<uint8_t>(face));
        return SendJava(0x07, p);
    }
    // PlayerControllerMP.syncCurrentPlayItem: C09 only when the selected hotbar slot differs
    // from the slot last reported, including after the server moved the selection with S09.
    void GameSession::JavaSyncHeldItem() {
        int selected;
        {
            std::lock_guard lock(statusMutex);
            selected = std::clamp(inventory.selected, 0, 8);
        }
        if (selected == javaSentHeldSlot)
            return;
        java::Writer p;
        p.U16(static_cast<uint16_t>(selected));
        if (SendJava(0x09, p))
            javaSentHeldSlot = selected;
    }
    // Minecraft.runTick: PlayerControllerMP.updateController runs first in every tick.
    void GameSession::JavaTickStart() {
        if (!IsJava() || !JavaTransport() || JavaTransport()->GetState() != java::Connection::State::Play)
            return;
        JavaSyncHeldItem();
        if (javaJoined && std::clamp(chunkRadius, 2, 16) != javaSentViewDistance)
            JavaSendClientSettings();
    }
    void GameSession::JavaTickAttackCooldown() {
        if (!javaModern && !IsJava1122())
            return;

        const auto held = JavaHeldStack();
        std::lock_guard lock(attrMutex);
        if (javaModern)
            javaAttack1201.Tick(held);
        else
            javaAttackCooldown.Tick(held);
    }

    void GameSession::JavaResetAttackCooldown() {
        std::lock_guard lock(attrMutex);
        if (javaModern)
            javaAttack1201.ticks = 0;
        else if (IsJava1122())
            javaAttackCooldown.Reset();
    }

    bool GameSession::JavaSprintAttackBonus() const {
        return JavaAttackStrength(0.5f) > 0.9f;
    }

    float GameSession::JavaAttackStrength(float partial, bool* slowAttack) const {
        std::lock_guard lock(attrMutex);
        if (slowAttack) {
            const double speed = javaModern ? javaAttack1201.speed : javaAttackCooldown.speed;
            *slowAttack = speed > 0 && static_cast<float>(20.0 / speed) > 5.f;
        }

        if (javaModern)
            return physics::java1201::AttackStrength(javaAttack1201.ticks, javaAttack1201.speed, partial);

        return IsJava1122() ? javaAttackCooldown.Strength(partial) : 1.0f;
    }

    size_t GameSession::JavaAttachedRocketCount() const {
        if (!javaModern && !IsJava1122())
            return 0;

        std::lock_guard lock(worldExtraMutex);
        return javaAttachedRockets.size();
    }
    // GameSettings.sendSettingsToServer: sent on join and when the options change.
    void GameSession::JavaSendClientSettings() {
        const int distance = std::clamp(chunkRadius, 2, 16);
        java::Writer settings;
        settings.String(javaModern ? "en_us" : "en_US");
        settings.U8(static_cast<uint8_t>(distance));
        settings.U8(0);
        settings.U8(1);
        settings.U8(0x7f);
        if (javaModern) {
            settings.Var(1);
            settings.U8(0);
            settings.U8(1);
        }

        if (SendJava(0x15, settings))
            javaSentViewDistance = distance;
    }

    bool GameSession::SendJavaAttack(uint64_t target) {
        JavaSyncHeldItem();
        java::Writer j;
        j.Var(static_cast<uint32_t>(target));
        j.Var(1);
        return SendJava(0x02, j);
    }
    bool GameSession::SendJavaInteractAt(uint64_t target, float x, float y, float z, bool offhand) {
        JavaSyncHeldItem();
        if (IsJava1122())
            return SendJava1122(java::v1122::InteractEntity(static_cast<uint32_t>(target),
                offhand ? java::v1122::Hand::Off : java::v1122::Hand::Main, std::array<float, 3>{x, y, z}));
        java::Writer j;
        j.Var(static_cast<uint32_t>(target));
        j.Var(2);
        j.F32(x);
        j.F32(y);
        j.F32(z);
        if (javaModern)
            j.Var(offhand ? 1 : 0);

        return SendJava(0x02, j);
    }
    bool GameSession::SendJavaInteract(uint64_t target, bool offhand) {
        JavaSyncHeldItem();
        if (IsJava1122())
            return SendJava1122(java::v1122::InteractEntity(static_cast<uint32_t>(target),
                offhand ? java::v1122::Hand::Off : java::v1122::Hand::Main));
        java::Writer j;
        j.Var(static_cast<uint32_t>(target));
        j.Var(0);
        if (javaModern)
            j.Var(offhand ? 1 : 0);

        return SendJava(0x02, j);
    }
    // C08: hit offsets are written as (int)(offset * 16.0F) truncated to a byte.
    bool GameSession::SendJavaBlockPlacement(int x, int y, int z, int face, float hitX, float hitY,
                                             float hitZ, bool offhand) {
        JavaSyncHeldItem();
        if (IsJava1122())
            return SendJava1122(java::v1122::BlockPlace(x, y, z, face,
                                                        offhand ? java::v1122::Hand::Off : java::v1122::Hand::Main,
                                                        hitX, hitY, hitZ));
        java::Writer p;
        if (javaModern) {
            p.Var(offhand ? 1 : 0);
            p.U64(java::v763::Position(x, y, z));
            p.Var(face);
            p.F32(hitX);
            p.F32(hitY);
            p.F32(hitZ);
            p.U8(0);
            p.Var(++javaSequence);
            return JavaTransport()->Send(0x31, p.bytes);
        }

        p.Position(x, y, z);
        p.U8(static_cast<uint8_t>(face));
        {
            std::lock_guard lock(statusMutex);
            java::WriteSlot(p, javaInventory.player[36 + std::clamp(inventory.selected, 0, 8)]);
        }
        for (float h : {hitX, hitY, hitZ})
            p.U8(static_cast<uint8_t>(std::isfinite(h) ? static_cast<int>(h * 16.0f) : 0));
        return SendJava(0x08, p);
    }
    // PlayerControllerMP.sendUseItem: C08 with position (-1,-1,-1) and direction 255.
    bool GameSession::SendJavaUseItem(bool offhand, std::optional<java::PositionLook> current) {
        JavaSyncHeldItem();
        if (IsJava1122())
            return SendJava1122(java::v1122::HandPacket(java::v1122::Serverbound::UseItem,
                                                         offhand ? java::v1122::Hand::Off : java::v1122::Hand::Main));
        java::Writer p;
        if (javaModern) {
            const auto view = current.value_or(java::PositionLook{javaPosition, pose.yaw, pose.pitch});
            if (!java::ValidPositionLook(view))
                return false;

            // This extra position packet does not advance the walking report timer.
            java::Writer position;
            java::v763::WritePlayerPose(position, view, pose.onGround);
            if (!JavaTransport()->Send(0x15, position.bytes))
                return false;

            java::v763::WriteUseItem(p, offhand, javaSequence + 1);
            if (!JavaTransport()->Send(0x32, p.bytes))
                return false;

            ++javaSequence;
            return true;
        }

        p.Position(-1, -1, -1);
        p.U8(255);
        {
            std::lock_guard lock(statusMutex);
            java::WriteSlot(p, javaInventory.player[36 + std::clamp(inventory.selected, 0, 8)]);
        }
        p.U8(0);
        p.U8(0);
        p.U8(0);
        return SendJava(0x08, p);
    }
    bool GameSession::SendJavaSwing(bool offhand) {
        if (IsJava1122())
            return SendJava1122(java::v1122::HandPacket(java::v1122::Serverbound::Animation,
                offhand ? java::v1122::Hand::Off : java::v1122::Hand::Main));
        java::Writer swing;
        if (javaModern)
            swing.Var(offhand ? 1 : 0);

        return SendJava(0x0a, swing);
    }
    // PlayerControllerMP.onStoppedUsingItem: RELEASE_USE_ITEM at BlockPos.ORIGIN facing DOWN.
    bool GameSession::SendJavaReleaseItem() {
        JavaSyncHeldItem();
        return SendJavaDigging(5, 0, 0, 0, 0);
    }
    bool GameSession::SendJavaStartElytra() {
        if (!IsJava1122())
            return false;
        java::Writer p;
        p.Var(static_cast<uint32_t>(runtimeId));
        p.Var(8); // START_FALL_FLYING
        p.Var(0);
        return SendJava(0x0b, p);
    }
    bool GameSession::SendJavaHorseJump(int power) {
        java::Writer p;
        p.Var(static_cast<uint32_t>(runtimeId));
        p.Var(5);
        p.Var(static_cast<uint32_t>(power));
        return SendJava(0x0b, p);
    }
    bool GameSession::JavaRidingHorse() const {
        const int64_t vehicle = ridingUid.load();
        if (!vehicle)
            return false;
        entity::Entity e;
        if (!entities.FindUnique(vehicle, e)) return false;
        return e.type == "minecraft:horse" || (IsJava1122() &&
            (e.type == "minecraft:donkey" || e.type == "minecraft:mule" ||
             e.type == "minecraft:skeleton_horse" || e.type == "minecraft:zombie_horse"));
    }
    bool GameSession::SendJavaPlace(int x, int y, int z, int face, const float click[3]) {
        if (face < 0 || (face > 5 && face != 255))
            return false;
        if (face == 255)
            return SendJavaUseItem();
        return SendJavaBlockPlacement(x, y, z, face, click[0], click[1], click[2]);
    }
}
