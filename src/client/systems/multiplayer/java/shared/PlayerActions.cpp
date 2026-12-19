#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/1.8.9/Session.hpp"
#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "client/systems/multiplayer/java/1.20.1/Session.hpp"
#include "network/java/1.20.1/Java1201.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"
#include "network/java/JavaMovement.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>

namespace perlin {
    java::PlayerActions::PlayerActions(GameSession& owner) : game(owner) {}

    bool java::PlayerActions::SendAbilities(bool fly) {
        auto& player = game.playerState;

        const bool next = fly && player.mayFly;
        java::Writer p;
        p.U8((game.javaPlay.invulnerable ? 1 : 0) | (next ? 2 : 0) | (player.mayFly ? 4 : 0) |
             (player.instabuild ? 8 : 0));
        p.F32(player.flySpeed);
        p.F32(player.walkSpeed);
        if (!game.javaPackets.Send(0x13, p))
            return false;
        player.isFlying = next;
        ++player.abilitiesSeq;
        return true;
    }

    // EntityPlayerSP.onUpdate (bew.t_). Riding players send C05 and C0C only. Walking
    // players send sprint then sneak transitions, then (only while they are the camera
    // entity) the C03 family chosen by onUpdateWalkingPlayer. Abilities are sent from
    // onLivingUpdate, which runs before either.
    bool java::PlayerActions::SendMove(const movement::MoveInput& input) {
        auto& motion = game.motionState;
        auto& packets = game.javaPackets;
        auto& play = game.javaPlay;

        if (!game.loadProgress.Initialized())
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
            if (!SendAbilities(has(InputFlag::StartFlying)))
                return false;
        }
        // The client's own position is what relative S08 teleports are added to.
        play.position = next.position;
        play.eyeHeight = input.eyeHeight;
        if (play.modern)
            play.collisionPose = input.javaCollisionPose;

        game.SetPose(input.position[0], input.position[1], input.position[2], input.yaw, input.pitch);
        motion.pose.onGround = input.onGround;
        if (input.javaRiding) {
            const auto& vehicle = input.javaVehicle;
            const bool controlled = vehicle && motion.ridingDriver.load() &&
                                    uint64_t(motion.ridingUid.load()) == vehicle->runtime;
            bool sendBoat = false;
            if (controlled && play.modern) {
                entity::Entity current;
                sendBoat = game.entities.Find(vehicle->runtime, current) &&
                           current.spawnSerial == vehicle->spawnSerial &&
                           current.javaVehicleCorrectionSerial == vehicle->correctionSerial;
            }

            if (sendBoat || (controlled && game.IsJava1122())) {
                if (!java::ValidPositionLook({vehicle->position, vehicle->yaw, vehicle->pitch}))
                    return false;

                if (sendBoat) {
                    java::Writer paddles;
                    java::v763::WritePaddles(paddles, vehicle->paddles);
                    if (!play.Transport()->Send(0x19, paddles.bytes))
                        return false;
                } else if (!packets.Send1122(
                               java::v1122::BoatPaddles(vehicle->paddles[0], vehicle->paddles[1]))) {
                    return false;
                }
            }

            java::Writer look;
            java::WriteLook(look, next.yaw, next.pitch, input.onGround);
            if (!packets.Send(0x05, look))
                return false;
            java::Writer steer;
            java::WriteSteer(steer, input.javaStrafe, input.javaForward, input.javaJump, input.javaSneak);
            if (!packets.Send(0x0c, steer))
                return false;

            if (sendBoat) {
                java::Writer position;
                java::v763::WriteVehicle(position, {vehicle->position, vehicle->yaw, vehicle->pitch});
                if (!play.Transport()->Send(0x18, position.bytes))
                    return false;
                // LocalPlayer.tick 1.20.1: after the vehicle move a controlling passenger
                // also runs sendIsSprintingIfNeeded (1.8.9 and 1.12.2 never do while riding).
                const bool sprinting = has(20) || has(25);
                if (sprinting != play.sentSprint) {
                    java::Writer p;
                    p.Var(static_cast<uint32_t>(motion.runtimeId));
                    p.Var(sprinting ? 3u : 4u);
                    p.Var(0);
                    if (!packets.Send(0x0b, p))
                        return false;
                    play.sentSprint = sprinting;
                }
            } else if (controlled && game.IsJava1122()) {
                if (!packets.Send1122(
                        java::v1122::VehiclePosition({vehicle->position, vehicle->yaw, vehicle->pitch})))
                    return false;
            }

            ++motion.authTick;
            ++motion.movePacketsSent;
            return true;
        }
        auto action = [&](uint32_t kind) {
            java::Writer p;
            p.Var(static_cast<uint32_t>(motion.runtimeId));
            p.Var(kind);
            p.Var(0);
            return packets.Send(0x0b, p);
        };
        const bool sprint = has(20) || has(25), sneak = has(8) || has(27);
        if (sprint != play.sentSprint) {
            if (!action(sprint ? 3 : 4))
                return false;
            play.sentSprint = sprint;
        }
        if (sneak != play.sentSneak) {
            if (!action(sneak ? 0 : 1))
                return false;
            play.sentSneak = sneak;
        }
        if (play.cameraEntity.load())
            return true; // isCurrentViewEntity() is false while spectating another entity.
        bool emitted = false;
        if (!game.javaSession || !game.javaSession->SendMovement(next, input.onGround, emitted))
            return false;
        if (emitted)
            ++motion.movePacketsSent;
        ++motion.authTick;
        if (input.hasBlockAction)
            SendBreakAction(input.blockAction.action, input.blockAction.x, input.blockAction.y,
                            input.blockAction.z, input.blockAction.face);
        return true;
    }

    // Bedrock-style break actions used by shared code paths: start, abort and finish.
    bool java::PlayerActions::SendBreakAction(uint32_t action, int x, int y, int z, int face) {
        if (action == 18 || action == 26 || action == 27)
            return true;
        if (action > 2)
            return false;
        return SendDigging(static_cast<int>(action), x, y, z, face);
    }

    bool java::PlayerActions::SendDigging(int action, int x, int y, int z, int face) {
        if (action < 0 || action > ((game.IsJava1122() || game.javaPlay.modern) ? 6 : 5) || face < 0 ||
            face > 5)
            return false;
        java::Writer p;
        p.U8(static_cast<uint8_t>(action));
        p.Position(x, y, z);
        p.U8(static_cast<uint8_t>(face));
        return game.javaPackets.Send(0x07, p);
    }

    // PlayerControllerMP.syncCurrentPlayItem: C09 only when the selected hotbar slot differs
    // from the slot last reported, including after the server moved the selection with S09.
    void java::PlayerActions::SyncHeldItem() {
        int selected;
        {
            std::lock_guard lock(game.statusMutex);
            selected = std::clamp(game.inventory.selected, 0, 8);
        }
        if (selected == game.javaPlay.sentHeldSlot)
            return;
        java::Writer p;
        p.U16(static_cast<uint16_t>(selected));
        if (game.javaPackets.Send(0x09, p))
            game.javaPlay.sentHeldSlot = selected;
    }

    // Minecraft.runTick: PlayerControllerMP.updateController runs first in every tick.
    void java::PlayerActions::BeginTick() {
        auto& play = game.javaPlay;

        if (!game.IsJava() || !play.Transport() ||
            play.Transport()->GetState() != java::Connection::State::Play)
            return;
        SyncHeldItem();
        if (play.joined && std::clamp(game.loadProgress.chunkRadius, 2, 16) != play.sentViewDistance)
            SendClientSettings();
    }

    void java::PlayerActions::TickAttackCooldown() {
        if (!game.javaPlay.modern && !game.IsJava1122())
            return;

        const auto held = game.javaInventory.HeldStack();
        std::lock_guard lock(game.playerState.attrMutex);
        if (game.javaPlay.modern)
            game.javaPlay.attack1201.Tick(held);
        else
            game.javaPlay.attackCooldown.Tick(held);
    }

    void java::PlayerActions::ResetAttackCooldown() {
        std::lock_guard lock(game.playerState.attrMutex);
        if (game.javaPlay.modern)
            game.javaPlay.attack1201.ticks = 0;
        else if (game.IsJava1122())
            game.javaPlay.attackCooldown.Reset();
    }

    bool java::PlayerActions::SprintAttackBonus() const {
        return AttackStrength(0.5f) > 0.9f;
    }

    float java::PlayerActions::AttackStrength(float partial, bool* slowAttack) const {
        std::lock_guard lock(game.playerState.attrMutex);
        if (slowAttack) {
            const double speed =
                game.javaPlay.modern ? game.javaPlay.attack1201.speed : game.javaPlay.attackCooldown.speed;
            *slowAttack = speed > 0 && static_cast<float>(20.0 / speed) > 5.f;
        }

        if (game.javaPlay.modern)
            return physics::java1201::AttackStrength(game.javaPlay.attack1201.ticks,
                                                     game.javaPlay.attack1201.speed, partial);

        return game.IsJava1122() ? game.javaPlay.attackCooldown.Strength(partial) : 1.0f;
    }

    size_t java::PlayerActions::AttachedRocketCount() const {
        if (!game.javaPlay.modern && !game.IsJava1122())
            return 0;

        std::lock_guard lock(game.worldExtraMutex);
        return game.javaPlay.attachedRockets.size();
    }

    // GameSettings.sendSettingsToServer: sent on join and when the options change.
    void java::PlayerActions::SendClientSettings() {
        const int distance = std::clamp(game.loadProgress.chunkRadius, 2, 16);
        java::Writer settings;
        settings.String(game.javaPlay.modern ? "en_us" : "en_US");
        settings.U8(static_cast<uint8_t>(distance));
        settings.U8(0);
        settings.U8(1);
        settings.U8(0x7f);
        if (game.javaPlay.modern) {
            settings.Var(1);
            settings.U8(0);
            settings.U8(1);
        }

        if (game.javaPackets.Send(0x15, settings))
            game.javaPlay.sentViewDistance = distance;
    }

    bool java::PlayerActions::SendAttack(uint64_t target) {
        SyncHeldItem();
        java::Writer j;
        j.Var(static_cast<uint32_t>(target));
        j.Var(1);
        return game.javaPackets.Send(0x02, j);
    }

    bool java::PlayerActions::SendInteractAt(uint64_t target, float x, float y, float z, bool offhand) {
        SyncHeldItem();
        const std::array<float, 3> point{x, y, z};
        return game.javaSession &&
               game.javaSession->SendNative(game.javaSession->EncodeInteract(
                   static_cast<uint32_t>(target), offhand, point, game.javaPlay.sentSneak));
    }

    bool java::PlayerActions::SendInteract(uint64_t target, bool offhand) {
        SyncHeldItem();
        return game.javaSession &&
               game.javaSession->SendNative(game.javaSession->EncodeInteract(
                   static_cast<uint32_t>(target), offhand, std::nullopt, game.javaPlay.sentSneak));
    }

    bool java::PlayerActions::SendUse(const std::optional<java::session::BlockHit>& hit, bool offhand) {
        SyncHeldItem();
        if (!game.javaSession)
            return false;
        if (game.IsJava1122())
            return game.javaSession->SendNative(java::session::v1122::EncodeUse(hit, offhand));

        if (game.javaPlay.modern) {
            if (!hit)
                return false;

            const auto packet = java::session::v1201::EncodeUse(*hit, offhand, game.javaPlay.sequence + 1);
            if (!game.javaSession->SendNative(packet))
                return false;

            ++game.javaPlay.sequence;
            return true;
        }

        java::session::Packet packet;
        {
            std::lock_guard lock(game.statusMutex);
            const auto& held = game.javaPlay.inventory.player[36 + std::clamp(game.inventory.selected, 0, 8)];
            packet = java::session::v189::EncodeUse(hit, held);
        }
        return game.javaSession->SendNative(packet);
    }

    bool java::PlayerActions::SendBlockPlacement(int x, int y, int z, int face, float hitX, float hitY,
                                                 float hitZ, bool offhand) {
        return SendUse(java::session::BlockHit{x, y, z, face, {hitX, hitY, hitZ}}, offhand);
    }

    bool java::PlayerActions::SendUseItem(bool offhand, std::optional<java::PositionLook> current) {
        if (!game.javaPlay.modern)
            return SendUse(std::nullopt, offhand);

        if (!game.javaPlay.Transport())
            return false;

        SyncHeldItem();
        java::Writer p;
        const auto view = current.value_or(java::PositionLook{
            game.javaPlay.position, game.motionState.pose.yaw, game.motionState.pose.pitch});
        if (!java::ValidPositionLook(view))
            return false;

        // This extra position packet does not advance the walking report timer.
        java::Writer position;
        java::v763::WritePlayerPose(position, view, game.motionState.pose.onGround);
        if (!game.javaPlay.Transport()->Send(0x15, position.bytes))
            return false;

        java::v763::WriteUseItem(p, offhand, game.javaPlay.sequence + 1);
        if (!game.javaPlay.Transport()->Send(0x32, p.bytes))
            return false;

        ++game.javaPlay.sequence;
        return true;
    }

    bool java::PlayerActions::SendSwingArm(const char*) {
        return SendSwing(false);
    }

    bool java::PlayerActions::SendSwing(bool offhand) {
        return game.javaSession && game.javaSession->SendNative(game.javaSession->EncodeSwing(offhand));
    }

    // PlayerControllerMP.onStoppedUsingItem: RELEASE_USE_ITEM at BlockPos.ORIGIN facing DOWN.
    bool java::PlayerActions::SendReleaseItem(const float[3]) {
        SyncHeldItem();
        return SendDigging(5, 0, 0, 0, 0);
    }

    bool java::PlayerActions::SendStartElytra() {
        if (!game.IsJava1122() && !game.javaPlay.modern)
            return false;
        java::Writer p;
        p.Var(static_cast<uint32_t>(game.motionState.runtimeId));
        p.Var(8); // START_FALL_FLYING
        p.Var(0);
        return game.javaPackets.Send(0x0b, p);
    }

    bool java::PlayerActions::SendHorseJump(int power) {
        java::Writer p;
        p.Var(static_cast<uint32_t>(game.motionState.runtimeId));
        p.Var(5);
        p.Var(static_cast<uint32_t>(power));
        return game.javaPackets.Send(0x0b, p);
    }

    // PlayerControllerMP.isRidingHorse.
    bool java::PlayerActions::RidingHorse() const {
        const int64_t vehicle = game.motionState.ridingUid.load();
        if (!vehicle)
            return false;
        entity::Entity e;
        if (!game.entities.FindUnique(vehicle, e))
            return false;
        return e.type == "minecraft:horse" ||
               (game.IsJava1122() &&
                (e.type == "minecraft:donkey" || e.type == "minecraft:mule" ||
                 e.type == "minecraft:skeleton_horse" || e.type == "minecraft:zombie_horse"));
    }

    bool java::PlayerActions::UseOnBlock(int x, int y, int z, int face, const float click[3]) {
        if (face < 0 || (face > 5 && face != 255))
            return false;
        if (face == 255)
            return SendUseItem();
        return SendBlockPlacement(x, y, z, face, click[0], click[1], click[2]);
    }

    void java::PlayerActions::ResetAttributesLocked() {
        auto& player = game.playerState;

        game.javaPlay.movementAttribute = {};
        game.javaPlay.attackCooldown = {};
        game.javaPlay.attack1201 = {};
        player.ownFlagWords[0] &= ~(uint64_t(entity::flag::Gliding) | uint64_t(entity::flag::UsingItem));
        player.serverUsingItem = false;
        player.serverStoppedUsingItem = false;
    }

    // PlayerCapabilities follow the game type (WorldSettings.GameType.configurePlayerCapabilities).
    void java::PlayerActions::ApplyGameType(int type) {
        auto& player = game.playerState;
        auto& play = game.javaPlay;

        player.gameType = type;
        game.ApplyGameTypeAbilities(type);
        if (type == 1) {
            play.invulnerable = true;
        } else if (type == 6) {
            player.mayFly = true;
            player.isFlying = true;
            player.noClip = true;
            player.instabuild = false;
            play.invulnerable = true;
        } else {
            play.invulnerable = false;
        }
        ++player.abilitiesSeq;
    }

    void java::PlayerActions::SetAuthorization(java::Connection::Authorize authorize) {
        game.javaPlay.authorize = std::move(authorize);
    }

    void java::PlayerActions::SetProfileTextures(java::Textures textures) {
        game.javaPlay.ownTextures = std::move(textures);
    }

    std::array<double, 3> java::PlayerActions::Position() const {
        return game.javaPlay.position;
    }

    void java::PlayerActions::SetLocalAppearance(bool enabled) {
        game.javaPlay.localAppearance = enabled;
    }

    bool java::PlayerActions::Invulnerable() const {
        return game.javaPlay.invulnerable;
    }

    void java::PlayerActions::AdjustFlySpeed(float delta) {
        auto& player = game.playerState;

        player.flySpeed = std::clamp(player.flySpeed + delta, 0.0f, 0.2f);
        ++player.abilitiesSeq;
    }

    int java::PlayerActions::TakeSprintState() {
        return game.javaPlay.sprintState.exchange(-1);
    }

    float java::PlayerActions::MovementSpeed() const {
        std::lock_guard lock(game.playerState.attrMutex);
        return game.javaPlay.movementAttribute.Speed();
    }

    void java::PlayerActions::SetSprintingAttribute(bool sprint) {
        std::lock_guard lock(game.playerState.attrMutex);
        game.javaPlay.movementAttribute.SetSprinting(sprint);
    }

    void java::PlayerActions::SetLookBlock(std::optional<std::array<int, 3>> block) {
        std::lock_guard lock(game.worldExtraMutex);
        game.javaPlay.lookBlock = block;
    }

    float java::PlayerActions::ReportedYaw() const {
        return game.javaSession ? game.javaSession->ReportedYaw() : 0.f;
    }

    bool java::PlayerActions::SendUseItemInAir(const float eye[3], bool held) {
        const float click[3] = {0, 0, 0};
        return UseOnBlock(-1, -1, -1, 255, click);
    }

    bool java::PlayerActions::SendInteractEntity(uint64_t targetRuntimeId, const float eye[3],
                                                 const float click[3]) {
        // Minecraft.rightClickMouse: INTERACT_AT with the hit offset; a non-marker armor
        // stand accepts it on the client, any other entity is then sent INTERACT.
        entity::Entity target;
        if (!game.entities.Find(targetRuntimeId, target))
            return false;
        if (!SendInteractAt(targetRuntimeId, static_cast<float>(click[0] - target.pos.x),
                            static_cast<float>(click[1] - target.pos.y),
                            static_cast<float>(click[2] - target.pos.z)))
            return false;
        if (target.type == "minecraft:armor_stand" && target.boxWidth > 0.f)
            return true;
        return SendInteract(targetRuntimeId);
    }

    bool java::PlayerActions::StopSleeping() {
        java::Writer packet;
        packet.Var(static_cast<uint32_t>(game.motionState.runtimeId));
        packet.Var(2);
        packet.Var(0);
        return game.javaPackets.Send(0x0b, packet);
    }

    bool java::PlayerActions::SendUseItemOnBlock(int x, int y, int z, int face, const float click[3],
                                                 const float[3], int, const int[3], bool) {
        return UseOnBlock(x, y, z, face, click);
    }

    bool java::PlayerActions::SendSpearAttack(const float[3], const float[3]) {
        return false;
    }

    bool java::PlayerActions::SendAttackEntity(uint64_t target, const float[3], const float[3]) {
        return SendAttack(target);
    }

    bool java::PlayerActions::SendLeaveVehicle() {
        // Java encodes dismounting in the sneak flag of the next movement packet.
        return false;
    }

    bool java::PlayerActions::SendPickBlock(int x, int y, int z) {
        return game.javaInventory.PickBlock(x, y, z);
    }

    bool java::PlayerActions::SendPickEntity(uint64_t runtimeId) {
        return game.javaInventory.PickEntity(runtimeId);
    }

    bool java::PlayerActions::SendCreditsFinished() {
        return RequestRespawn();
    }

    bool java::PlayerActions::RequestRespawn() {
        java::Writer p;
        p.Var(0);
        return game.javaPackets.Send(0x16, p);
    }

    bool java::PlayerActions::DropSelected(int count) {
        if (count < 0)
            return false;
        java::Writer p;
        p.U8(count == 0 || count > 1 ? 3 : 4);
        p.Position(0, 0, 0);
        p.U8(0);
        return game.javaPackets.Send(0x07, p);
    }

    int java::PlayerActions::PassengerIndex() const {
        return game.motionState.javaPassengerIndex.load();
    }

    int java::PlayerActions::PassengerCount() const {
        return game.motionState.javaPassengerCount.load();
    }

    void java::PlayerActions::SetProfileId(std::string uuid) {
        game.javaPlay.profileId = std::move(uuid);
    }
}
