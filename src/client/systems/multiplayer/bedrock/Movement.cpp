#include "client/systems/resources/Brand.hpp"
#include "util/Paths.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"

#include "client/systems/mods/ModManager.hpp"
#include "util/SimClock.hpp"
#include "util/GamePerformance.hpp"
#include "util/SystemInfo.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "client/systems/multiplayer/DeviceProfile.hpp"
#include "client/systems/multiplayer/DefaultSkinGeometry.hpp"

#include "network/bedrock/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/bedrock/LoginClaims.hpp"
#include "network/bedrock/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/bedrock/BatchCodec.hpp"

#include <algorithm>
#include <unordered_set>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <streambuf>
#include <thread>
#include "util/Log.hpp"

namespace perlin {
    using namespace batchcodec;
    using proto::PlayerAuthInputPacket;

    void GameSession::NoteHurt() {
        const auto now = std::chrono::steady_clock::now();
        {
            std::lock_guard lock(playerState.hurtMutex);
            playerState.lastHurtAt = now;
            const bool recentKnock = playerState.knockAt.time_since_epoch().count() != 0 &&
                                     now - playerState.knockAt < std::chrono::milliseconds(150);
            playerState.hurtSource.known = recentKnock;
            playerState.hurtSource.dx = recentKnock ? -playerState.knockX : 0.0f;
            playerState.hurtSource.dz = recentKnock ? -playerState.knockZ : 0.0f;
            playerState.hurtSource.serial++;
        }
        playerState.hurtCounter++;
    }

    void GameSession::NoteKnockback(float vx, float vz) {
        if (std::hypot(vx, vz) <= 1.0e-6f)
            return;
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(playerState.hurtMutex);
        playerState.knockX = vx;
        playerState.knockZ = vz;
        playerState.knockAt = now;
        if (playerState.lastHurtAt.time_since_epoch().count() != 0 &&
            now - playerState.lastHurtAt < std::chrono::milliseconds(150)) {
            playerState.hurtSource.known = true;
            playerState.hurtSource.dx = -vx;
            playerState.hurtSource.dz = -vz;
            playerState.hurtSource.serial++;
        }
    }

    bool GameSession::SendPlayerAuthInput() {
        return SendPlayerAuthInputWithFlags({}, motionState.pose.pitch, motionState.pose.yaw);
    }

    void GameSession::ResetMovementProtocolState() {
        std::lock_guard lock(motionState.pendingInputMutex);
        ++motionState.movementInputEpoch;
        motionState.pendingInputFlags.clear();
        motionState.pendingBlockActions.clear();
        motionState.blockActionGroup = 0;
        motionState.pendingTeleportAck = false;
        motionState.pendingTeleportSerial = 0;
        loadProgress.initializedSent = false;
        loadProgress.spawnPlacementPending = false;
        loadProgress.spawnPoseConfirmed = false;
        motionState.authTick = 0;
        motionState.haveLastAuthPos = false;
        motionState.movePacketsSent = 0;
        playerState.predictionSyncCountdown = -1;
    }

    void GameSession::QueueTeleportAcknowledgment() {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.pendingTeleportAck = true;
        ++motionState.pendingTeleportSerial;
    }

    bool GameSession::SendPlayerAuthInputWithFlags(const std::vector<uint32_t>& flags, float pitchOverride,
                                                   float yawOverride, uint32_t action, int bx, int by, int bz,
                                                   int face) {
        if (!motionState.pose.known)
            return false;
        MoveInput in;
        in.flags = flags;
        in.yaw = yawOverride;
        in.pitch = pitchOverride;
        in.position[0] = motionState.pose.x;
        in.position[1] = motionState.pose.y;
        in.position[2] = motionState.pose.z;
        auto has = [&](uint32_t id) {
            return std::ranges::find(flags, id) != flags.end();
        };
        in.moveX = (has(InputFlag::Left) ? 1.0f : 0.0f) - (has(InputFlag::Right) ? 1.0f : 0.0f);
        in.moveZ = (has(InputFlag::Up) ? 1.0f : 0.0f) - (has(InputFlag::Down) ? 1.0f : 0.0f);
        if (motionState.haveLastAuthPos) {
            in.delta[0] = motionState.pose.x - motionState.lastAuthPos[0];
            in.delta[1] = motionState.pose.y - motionState.lastAuthPos[1];
            in.delta[2] = motionState.pose.z - motionState.lastAuthPos[2];
        }
        in.hasDelta = true;
        if (action != UINT32_MAX) {
            in.hasBlockAction = true;
            in.blockAction = {action, bx, by, bz, face};
        }
        return SendMoveInput(in);
    }

    bool GameSession::SendMoveInput(const MoveInput& input) {
        if (IsJava())
            return SendJavaMove(input);
        const net::context::ScopedSettings codecScope(PacketCodecSettings());
        if (!Initialized() || !movement::ValidMoveInput(input))
            return false;

        std::vector<uint32_t> inputFlags;
        inputFlags.reserve(input.flags.size() + 3);
        auto add = [&](uint32_t id) {
            if (std::ranges::find(inputFlags, id) == inputFlags.end())
                inputFlags.push_back(id);
        };
        for (uint32_t id : input.flags)
            if (id <= 65)
                add(id);

        std::vector<BlockActionData> actions;
        if (input.hasBlockAction)
            actions.push_back(input.blockAction);
        size_t pendingFlagCount = 0, pendingActionCount = 0;
        uint64_t inputEpoch = 0, teleportSerial = 0;
        bool acknowledgeTeleport = false;
        {
            std::lock_guard lock(motionState.pendingInputMutex);
            inputEpoch = motionState.movementInputEpoch;
            pendingFlagCount = motionState.pendingInputFlags.size();
            for (uint32_t id : motionState.pendingInputFlags)
                add(id);
            acknowledgeTeleport = motionState.pendingTeleportAck;
            teleportSerial = motionState.pendingTeleportSerial;
            if (acknowledgeTeleport)
                add(InputFlag::HandledTeleport);
            if (!motionState.pendingBlockActions.empty()) {
                const uint32_t group = motionState.pendingBlockActions.front().group;
                for (const auto& action : motionState.pendingBlockActions) {
                    if (action.group != group)
                        break;
                    actions.push_back(action);
                    ++pendingActionCount;
                }
            }
        }
        const bool hasAction = !actions.empty();
        if (hasAction)
            add(InputFlag::PerformBlockActions);

        if (input.predictedVehicle)
            add(static_cast<uint32_t>(proto::InputData::ClientPredictedVehicle));

        float mx = input.moveX, mz = input.moveZ;
        const float mlen = std::sqrt(mx * mx + mz * mz);
        if (mlen > 1.0f) {
            mx /= mlen;
            mz /= mlen;
        }

        constexpr float kPi = 3.14159265358979323846f;
        const float yaw = input.yaw * (kPi / 180.0f);
        const float pitch = input.pitch * (kPi / 180.0f);
        const float cp = std::cos(pitch);

        PlayerAuthInputPacket f;
        f.pitch = input.pitch;
        f.yaw = input.yaw;
        f.position = {input.position[0], input.position[1] + input.eyeHeight, input.position[2]};
        f.moveVector = {mx, mz};
        f.headYaw = input.yaw;
        f.inputData.reserve(inputFlags.size());
        for (uint32_t id : inputFlags)
            f.inputData.push_back(static_cast<proto::InputData>(id));
        f.inputMode = static_cast<proto::PlayerAuthInputPacketInputMode>(input.device);
        f.playMode = proto::PlayerAuthInputPacketPlayMode::Normal;
        f.interactionModel = static_cast<proto::PlayerAuthInputPacketInteractionModel>(input.interaction);
        f.interactRotation = {input.pitch, input.yaw};
        f.tick = motionState.authTick + 1;
        f.delta = {input.delta[0], input.delta[1], input.delta[2]};
        if (hasAction) {
            std::vector<proto::PlayerAuthInputPacketBlockActionEntry> entries;
            entries.reserve(actions.size());
            for (const BlockActionData& action : actions) {
                proto::PlayerAuthInputPacketBlockActionEntry entry;
                entry.action = static_cast<proto::Action>(action.action);
                entry.position = {action.x, action.y, action.z};
                entry.face = action.face;
                entries.push_back(entry);
            }
            f.blockAction = std::move(entries);
        }
        if (input.predictedVehicle) {
            f.vehicleRotation = proto::Vec2F{(*input.vehicleRotation)[0], (*input.vehicleRotation)[1]};
            f.predictedVehicle = *input.predictedVehicle;
        }
        f.analogueMoveVector = {input.analogX, input.analogZ};
        if (input.cameraOrientation) {
            const auto& direction = *input.cameraOrientation;
            f.cameraOrientation = {direction[0], direction[1], direction[2]};
        } else {
            f.cameraOrientation = {-std::sin(yaw) * cp, -std::sin(pitch), std::cos(yaw) * cp};
        }
        {
            float rx = input.rawX, rz = input.rawZ;
            const float rl = rx * rx + rz * rz;
            if (rl > 1.0f) {
                const float inv = 1.0f / std::sqrt(rl);
                rx *= inv;
                rz *= inv;
            }
            f.rawMoveVector = {rx, rz};
        }
        std::vector<uint8_t> body;
        if (!net::EncodeChecked(f, body)) {
            Log("net", "refusing to send malformed PlayerAuthInput");
            return false;
        }
        // Ticks identify simulated frames, including frames whose transport
        // fails. Pending acknowledgments/actions belong to accepted sends.
        motionState.authTick = f.tick;
        if (!Transmit(PlayerAuthInputPacket::kId, body, true))
            return false;
        {
            std::lock_guard lock(motionState.pendingInputMutex);
            if (inputEpoch != motionState.movementInputEpoch)
                return false;
            motionState.pendingInputFlags.erase(motionState.pendingInputFlags.begin(),
                                                motionState.pendingInputFlags.begin() + pendingFlagCount);
            for (size_t i = 0; i < pendingActionCount; ++i)
                motionState.pendingBlockActions.pop_front();
            if (acknowledgeTeleport && teleportSerial == motionState.pendingTeleportSerial)
                motionState.pendingTeleportAck = false;
            std::copy(std::begin(input.position), std::end(input.position),
                      std::begin(motionState.lastAuthPos));
            motionState.lastAuthHead[0] = f.position.x;
            motionState.lastAuthHead[1] = f.position.y;
            motionState.lastAuthHead[2] = f.position.z;
            motionState.haveLastAuthPos = true;
        }
        if (motionState.movePacketsSent < 3 || motionState.movePacketsSent % 200 == 0)
            Log("move", "input #{} tick={} eye=({},{},{}) move=({},{}) flags={}", motionState.movePacketsSent,
                f.tick, f.position.x, f.position.y, f.position.z, f.moveVector.x, f.moveVector.z,
                f.inputData.size());
        motionState.movePacketsSent++;
        if (playerState.predictionSyncCountdown > 0)
            --playerState.predictionSyncCountdown;
        if (playerState.predictionSyncCountdown == 0 && SendPredictionSync())
            playerState.predictionSyncCountdown = -1;
        return true;
    }

    bool GameSession::SendPredictionSync() {
        proto::ClientMovementPredictionSyncPacket p;
        {
            std::lock_guard lk(playerState.attrMutex);
            const auto value = [&](const char* name, float fallback, bool required, bool& ok) {
                const auto it = playerState.ownAttributes.find(name);
                if (it == playerState.ownAttributes.end() || !std::isfinite(it->second)) {
                    if (required)
                        ok = false;
                    return fallback;
                }
                return it->second;
            };
            bool ok = true;
            p.movementSpeed = value("minecraft:movement", 0.0f, true, ok);
            p.underwaterMovementSpeed = value("minecraft:underwater_movement", 0.0f, true, ok);
            p.lavaMovementSpeed = value("minecraft:lava_movement", 0.0f, true, ok);
            p.jumpStrength = value("minecraft:horse.jump_strength", 0.0f, true, ok);
            p.health = value("minecraft:health", 0.0f, true, ok);
            p.hunger = value("minecraft:player.hunger", 0.0f, true, ok);
            p.unknownAttribute1 = value("minecraft:friction_modifier", 1.0f, false, ok);
            p.unknownAttribute2 = value("minecraft:bounciness", 0.0f, false, ok);
            p.unknownAttribute3 = value("minecraft:air_drag_modifier", 1.0f, false, ok);
            if (!ok)
                return false;
            p.dataFlags = playerState.ownFlagWords;
            p.boundingBox.scale = playerState.ownScale;
            p.boundingBox.width = playerState.ownWidth;
            p.boundingBox.height = playerState.ownHeight;
        }
        p.entityUniqueId = motionState.uniqueId;
        // Prediction sync has always sent this bit clear, independently of flight permissions.
        p.isFlying = false;
        Log("move", "prediction sync");
        return Send(p);
    }

    bool GameSession::SendPlayerAuthInputBlockAction(uint32_t action, int bx, int by, int bz, int face) {
        if (IsJava())
            return SendJavaDig(action, bx, by, bz, face);
        if (!serverAuthBreaking.load()) {
            if (action == 26 || action == 27)
                return true;
            proto::PlayerActionPacket a;
            a.runtimeEntityId = motionState.runtimeId;
            a.action = static_cast<proto::Action>(action);
            a.position = {bx, by, bz};
            a.resultPosition = {0, 0, 0};
            a.face = face;
            const bool ok = Send(a);
            if (action == 2) {
                proto::InventoryTransactionPacket t;
                t.transaction.transactionType = proto::TransactionTransactionType::ItemUse;
                proto::TransactionUseItem u;
                int selected = 0;
                {
                    std::lock_guard lock(statusMutex);
                    selected = std::clamp(inventory.selected, 0, 8);
                    u.heldItem = inventoryState.inventoryRaw[selected];
                }
                u.actionType = proto::TransactionUseItemActionType::BreakBlock;
                u.triggerType = proto::TransactionUseItemTriggerType::PlayerInput;
                u.blockPosition = {bx, by, bz};
                u.face = static_cast<uint8_t>(face);
                u.hotbarSlot = selected;
                u.hand = proto::TransactionUseItemHand::MainHand;
                u.playerPos = {motionState.lastAuthPos[0], motionState.lastAuthPos[1] + 1.62f,
                               motionState.lastAuthPos[2]};
                u.clickPos = {0.5f, 0.5f, 0.5f};
                bool loaded = false;
                const uint16_t id = netLevel.GetBlock(bx, by, bz, loaded);
                u.blockRuntimeId = loaded ? static_cast<uint32_t>(blockPalette.RuntimeId(id)) : 0;
                u.clientPrediction = proto::TransactionUseItemClientPrediction::Success;
                t.transaction.transactionData = u;
                Send(t);
            }
            return ok;
        }
        {
            std::lock_guard lock(motionState.pendingInputMutex);
            if (motionState.pendingBlockActions.size() < 64)
                motionState.pendingBlockActions.push_back(
                    {action, bx, by, bz, face, motionState.blockActionGroup});
        }
        return true;
    }

    void GameSession::QueueServerMotion(ServerMotion motion) {
        if (motion.poseChanged && !IsJava()) {
            motion.pos[0] = motionState.pose.x;
            motion.pos[1] = motionState.pose.y;
            motion.pos[2] = motionState.pose.z;
        }
        motionState.serverMotions.push_back(motion);
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
            Log("move", "queued_motion depth={} teleport={} correction={} stamped={} tick={} ground={}",
                motionState.serverMotions.size(), motion.teleport, motion.correction, motion.stampedVelocity,
                motion.tick, motion.onGround);
    }

    bool GameSession::TakeServerMotion(ServerMotion& out) {
        if (motionState.serverMotions.empty())
            return false;
        out = motionState.serverMotions.front();
        motionState.serverMotions.pop_front();
        return true;
    }

    bool GameSession::TakeVehicleCorrection(VehicleCorrection& out) {
        std::lock_guard lock(motionState.vehicleCorrectionMutex);
        if (motionState.vehicleCorrections.empty())
            return false;
        out = motionState.vehicleCorrections.front();
        motionState.vehicleCorrections.pop_front();
        return true;
    }

    void GameSession::SetPose(float x, float y, float z, float yaw, float pitch) {
        if (!movement::ValidPlayerPosition(x, y, z) || !std::isfinite(yaw) || !std::isfinite(pitch))
            return;

        motionState.pose.x = x;
        motionState.pose.y = y;
        motionState.pose.z = z;
        motionState.pose.yaw = yaw;
        motionState.pose.pitch = pitch;
        motionState.pose.headYaw = yaw;
        motionState.pose.known = true;
    }

    void GameSession::RequestRespawn() {
        if (IsJava()) {
            java::Writer p;
            p.Var(0);
            SendJava(0x16, p);
            return;
        }
        proto::RespawnPacket r;
        r.position = {0, 0, 0};
        r.state = 2;
        r.runtimeEntityId = motionState.runtimeId;
        Log("bedrock", "respawn requested (client ready, runtime {})", motionState.runtimeId);
        Send(r);
    }

    bool GameSession::SendPlayerAction(uint32_t action, int bx, int by, int bz, int face) {
        if (IsJava())
            return SendJavaDig(action, bx, by, bz, face);
        proto::PlayerActionPacket p;
        p.runtimeEntityId = motionState.runtimeId;
        p.action = static_cast<proto::Action>(action);
        p.position = {bx, by, bz};
        p.resultPosition = p.position;
        p.face = face;
        Log("bedrock", "PlayerAction {} at ({},{},{})", action, bx, by, bz);
        return Send(p);
    }

}
