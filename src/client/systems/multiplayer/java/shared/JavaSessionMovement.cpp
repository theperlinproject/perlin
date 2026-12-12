#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/1.8.9/Session.hpp"
#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "network/java/JavaMovement.hpp"
#include "network/java/1.20.1/Java1201.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>

namespace perlin {
    bool GameSession::SendJavaAbilities(bool fly) {
        const bool next = fly && playerState.mayFly;
        java::Writer p;
        p.U8((javaPlay.invulnerable ? 1 : 0) | (next ? 2 : 0) | (playerState.mayFly ? 4 : 0) |
             (playerState.instabuild ? 8 : 0));
        p.F32(playerState.flySpeed);
        p.F32(playerState.walkSpeed);
        if (!SendJava(0x13, p))
            return false;
        playerState.isFlying = next;
        ++playerState.abilitiesSeq;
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
        javaPlay.position = next.position;
        javaPlay.eyeHeight = input.eyeHeight;
        if (javaPlay.modern)
            javaPlay.collisionPose = input.javaCollisionPose;

        SetPose(input.position[0], input.position[1], input.position[2], input.yaw, input.pitch);
        motionState.pose.onGround = input.onGround;
        if (input.javaRiding) {
            const auto& vehicle = input.javaVehicle;
            const bool controlled = vehicle && motionState.ridingDriver.load() &&
                                    uint64_t(motionState.ridingUid.load()) == vehicle->runtime;
            bool sendBoat = false;
            if (controlled && javaPlay.modern) {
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

            ++motionState.authTick;
            ++motionState.movePacketsSent;
            return true;
        }
        auto action = [&](uint32_t kind) {
            java::Writer p;
            p.Var(static_cast<uint32_t>(motionState.runtimeId));
            p.Var(kind);
            p.Var(0);
            return SendJava(0x0b, p);
        };
        const bool sprint = has(20) || has(25), sneak = has(8) || has(27);
        if (sprint != javaPlay.sentSprint) {
            if (!action(sprint ? 3 : 4))
                return false;
            javaPlay.sentSprint = sprint;
        }
        if (sneak != javaPlay.sentSneak) {
            if (!action(sneak ? 0 : 1))
                return false;
            javaPlay.sentSneak = sneak;
        }
        if (javaPlay.cameraEntity.load())
            return true; // isCurrentViewEntity() is false while spectating another entity.
        bool emitted = false;
        if (!javaSession || !javaSession->SendMovement(next, input.onGround, emitted))
            return false;
        if (emitted)
            ++motionState.movePacketsSent;
        ++motionState.authTick;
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
        if (action < 0 || action > ((IsJava1122() || javaPlay.modern) ? 6 : 5) || face < 0 || face > 5)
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
        if (selected == javaPlay.sentHeldSlot)
            return;
        java::Writer p;
        p.U16(static_cast<uint16_t>(selected));
        if (SendJava(0x09, p))
            javaPlay.sentHeldSlot = selected;
    }
    // Minecraft.runTick: PlayerControllerMP.updateController runs first in every tick.
    void GameSession::JavaTickStart() {
        if (!IsJava() || !JavaTransport() || JavaTransport()->GetState() != java::Connection::State::Play)
            return;
        JavaSyncHeldItem();
        if (javaPlay.joined && std::clamp(loadProgress.chunkRadius, 2, 16) != javaPlay.sentViewDistance)
            JavaSendClientSettings();
    }
    void GameSession::JavaTickAttackCooldown() {
        if (!javaPlay.modern && !IsJava1122())
            return;

        const auto held = JavaHeldStack();
        std::lock_guard lock(playerState.attrMutex);
        if (javaPlay.modern)
            javaPlay.attack1201.Tick(held);
        else
            javaPlay.attackCooldown.Tick(held);
    }

    void GameSession::JavaResetAttackCooldown() {
        std::lock_guard lock(playerState.attrMutex);
        if (javaPlay.modern)
            javaPlay.attack1201.ticks = 0;
        else if (IsJava1122())
            javaPlay.attackCooldown.Reset();
    }

    bool GameSession::JavaSprintAttackBonus() const {
        return JavaAttackStrength(0.5f) > 0.9f;
    }

    float GameSession::JavaAttackStrength(float partial, bool* slowAttack) const {
        std::lock_guard lock(playerState.attrMutex);
        if (slowAttack) {
            const double speed = javaPlay.modern ? javaPlay.attack1201.speed : javaPlay.attackCooldown.speed;
            *slowAttack = speed > 0 && static_cast<float>(20.0 / speed) > 5.f;
        }

        if (javaPlay.modern)
            return physics::java1201::AttackStrength(javaPlay.attack1201.ticks, javaPlay.attack1201.speed,
                                                     partial);

        return IsJava1122() ? javaPlay.attackCooldown.Strength(partial) : 1.0f;
    }

    size_t GameSession::JavaAttachedRocketCount() const {
        if (!javaPlay.modern && !IsJava1122())
            return 0;

        std::lock_guard lock(worldExtraMutex);
        return javaPlay.attachedRockets.size();
    }
    // GameSettings.sendSettingsToServer: sent on join and when the options change.
    void GameSession::JavaSendClientSettings() {
        const int distance = std::clamp(loadProgress.chunkRadius, 2, 16);
        java::Writer settings;
        settings.String(javaPlay.modern ? "en_us" : "en_US");
        settings.U8(static_cast<uint8_t>(distance));
        settings.U8(0);
        settings.U8(1);
        settings.U8(0x7f);
        if (javaPlay.modern) {
            settings.Var(1);
            settings.U8(0);
            settings.U8(1);
        }

        if (SendJava(0x15, settings))
            javaPlay.sentViewDistance = distance;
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
        const std::array<float, 3> point{x, y, z};
        return javaSession && javaSession->SendNative(javaSession->EncodeInteract(
                                  static_cast<uint32_t>(target), offhand, point, javaPlay.sentSneak));
    }

    bool GameSession::SendJavaInteract(uint64_t target, bool offhand) {
        JavaSyncHeldItem();
        return javaSession && javaSession->SendNative(javaSession->EncodeInteract(
                                  static_cast<uint32_t>(target), offhand, std::nullopt, javaPlay.sentSneak));
    }

    bool GameSession::SendJavaUse(const std::optional<java::session::BlockHit>& hit, bool offhand) {
        JavaSyncHeldItem();
        if (!javaSession)
            return false;
        if (IsJava1122())
            return javaSession->SendNative(java::session::v1122::EncodeUse(hit, offhand));

        if (javaPlay.modern) {
            if (!hit)
                return false;

            java::session::Packet packet{0x31, {}};
            packet.body.Var(offhand ? 1 : 0);
            packet.body.U64(java::v763::Position(hit->x, hit->y, hit->z));
            packet.body.Var(hit->face);
            for (float coordinate : hit->cursor)
                packet.body.F32(coordinate);
            packet.body.U8(0);
            packet.body.Var(javaPlay.sequence + 1);
            if (!javaSession->SendNative(packet))
                return false;

            ++javaPlay.sequence;
            return true;
        }

        java::session::Packet packet;
        {
            std::lock_guard lock(statusMutex);
            const auto& held = javaPlay.inventory.player[36 + std::clamp(inventory.selected, 0, 8)];
            packet = java::session::v189::EncodeUse(hit, held);
        }
        return javaSession->SendNative(packet);
    }

    bool GameSession::SendJavaBlockPlacement(int x, int y, int z, int face, float hitX, float hitY,
                                             float hitZ, bool offhand) {
        return SendJavaUse(java::session::BlockHit{x, y, z, face, {hitX, hitY, hitZ}}, offhand);
    }

    bool GameSession::SendJavaUseItem(bool offhand, std::optional<java::PositionLook> current) {
        if (!javaPlay.modern)
            return SendJavaUse(std::nullopt, offhand);

        if (!JavaTransport())
            return false;

        JavaSyncHeldItem();
        java::Writer p;
        const auto view = current.value_or(
            java::PositionLook{javaPlay.position, motionState.pose.yaw, motionState.pose.pitch});
        if (!java::ValidPositionLook(view))
            return false;

        // This extra position packet does not advance the walking report timer.
        java::Writer position;
        java::v763::WritePlayerPose(position, view, motionState.pose.onGround);
        if (!JavaTransport()->Send(0x15, position.bytes))
            return false;

        java::v763::WriteUseItem(p, offhand, javaPlay.sequence + 1);
        if (!JavaTransport()->Send(0x32, p.bytes))
            return false;

        ++javaPlay.sequence;
        return true;
    }

    bool GameSession::SendJavaSwing(bool offhand) {
        return javaSession && javaSession->SendNative(javaSession->EncodeSwing(offhand));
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
        p.Var(static_cast<uint32_t>(motionState.runtimeId));
        p.Var(8); // START_FALL_FLYING
        p.Var(0);
        return SendJava(0x0b, p);
    }
    bool GameSession::SendJavaHorseJump(int power) {
        java::Writer p;
        p.Var(static_cast<uint32_t>(motionState.runtimeId));
        p.Var(5);
        p.Var(static_cast<uint32_t>(power));
        return SendJava(0x0b, p);
    }
    bool GameSession::JavaRidingHorse() const {
        const int64_t vehicle = motionState.ridingUid.load();
        if (!vehicle)
            return false;
        entity::Entity e;
        if (!entities.FindUnique(vehicle, e))
            return false;
        return e.type == "minecraft:horse" ||
               (IsJava1122() && (e.type == "minecraft:donkey" || e.type == "minecraft:mule" ||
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
