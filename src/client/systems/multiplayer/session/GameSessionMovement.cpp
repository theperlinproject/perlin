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

#include "network/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/LoginClaims.hpp"
#include "network/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/BatchCodec.hpp"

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
            std::lock_guard lock(hurtMutex);
            lastHurtAt = now;
            const bool recentKnock =
                knockAt.time_since_epoch().count() != 0 && now - knockAt < std::chrono::milliseconds(150);
            hurtSource.known = recentKnock;
            hurtSource.dx = recentKnock ? -knockX : 0.0f;
            hurtSource.dz = recentKnock ? -knockZ : 0.0f;
            hurtSource.serial++;
        }
        hurtCounter++;
    }

    void GameSession::NoteKnockback(float vx, float vz) {
        if (std::hypot(vx, vz) <= 1.0e-6f)
            return;
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(hurtMutex);
        knockX = vx;
        knockZ = vz;
        knockAt = now;
        if (lastHurtAt.time_since_epoch().count() != 0 && now - lastHurtAt < std::chrono::milliseconds(150)) {
            hurtSource.known = true;
            hurtSource.dx = -vx;
            hurtSource.dz = -vz;
            hurtSource.serial++;
        }
    }

    bool GameSession::SendPlayerAuthInput() {
        return SendPlayerAuthInputWithFlags({}, pose.pitch, pose.yaw);
    }

    void GameSession::ResetMovementProtocolState() {
        std::lock_guard lock(pendingInputMutex);
        ++movementInputEpoch;
        pendingInputFlags.clear();
        pendingBlockActions.clear();
        blockActionGroup = 0;
        pendingTeleportAck = false;
        pendingTeleportSerial = 0;
        initializedSent = false;
        spawnPlacementPending = false;
        spawnPoseConfirmed = false;
        authTick = 0;
        haveLastAuthPos = false;
        movePacketsSent = 0;
        predictionSyncCountdown = -1;
    }

    void GameSession::QueueTeleportAcknowledgment() {
        std::lock_guard lock(pendingInputMutex);
        pendingTeleportAck = true;
        ++pendingTeleportSerial;
    }

    bool GameSession::SendPlayerAuthInputWithFlags(const std::vector<uint32_t>& flags, float pitchOverride,
                                                   float yawOverride, uint32_t action, int bx, int by, int bz,
                                                   int face) {
        if (!pose.known)
            return false;
        MoveInput in;
        in.flags = flags;
        in.yaw = yawOverride;
        in.pitch = pitchOverride;
        in.position[0] = pose.x;
        in.position[1] = pose.y;
        in.position[2] = pose.z;
        auto has = [&](uint32_t id) { return std::ranges::find(flags, id) != flags.end(); };
        in.moveX = (has(InputFlag::Left) ? 1.0f : 0.0f) - (has(InputFlag::Right) ? 1.0f : 0.0f);
        in.moveZ = (has(InputFlag::Up) ? 1.0f : 0.0f) - (has(InputFlag::Down) ? 1.0f : 0.0f);
        if (haveLastAuthPos) {
            in.delta[0] = pose.x - lastAuthPos[0];
            in.delta[1] = pose.y - lastAuthPos[1];
            in.delta[2] = pose.z - lastAuthPos[2];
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
            std::lock_guard lock(pendingInputMutex);
            inputEpoch = movementInputEpoch;
            pendingFlagCount = pendingInputFlags.size();
            for (uint32_t id : pendingInputFlags)
                add(id);
            acknowledgeTeleport = pendingTeleportAck;
            teleportSerial = pendingTeleportSerial;
            if (acknowledgeTeleport)
                add(InputFlag::HandledTeleport);
            if (!pendingBlockActions.empty()) {
                const uint32_t group = pendingBlockActions.front().group;
                for (const auto& action : pendingBlockActions) {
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
        f.tick = authTick + 1;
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
        authTick = f.tick;
        if (!Transmit(PlayerAuthInputPacket::kId, body, true))
            return false;
        {
            std::lock_guard lock(pendingInputMutex);
            if (inputEpoch != movementInputEpoch)
                return false;
            pendingInputFlags.erase(pendingInputFlags.begin(), pendingInputFlags.begin() + pendingFlagCount);
            for (size_t i = 0; i < pendingActionCount; ++i)
                pendingBlockActions.pop_front();
            if (acknowledgeTeleport && teleportSerial == pendingTeleportSerial)
                pendingTeleportAck = false;
            std::copy(std::begin(input.position), std::end(input.position), std::begin(lastAuthPos));
            lastAuthHead[0] = f.position.x;
            lastAuthHead[1] = f.position.y;
            lastAuthHead[2] = f.position.z;
            haveLastAuthPos = true;
        }
        if (movePacketsSent < 3 || movePacketsSent % 200 == 0)
            Log("move", "input #{} tick={} eye=({},{},{}) move=({},{}) flags={}", movePacketsSent, f.tick,
                f.position.x, f.position.y, f.position.z, f.moveVector.x, f.moveVector.z, f.inputData.size());
        movePacketsSent++;
        if (predictionSyncCountdown > 0)
            --predictionSyncCountdown;
        if (predictionSyncCountdown == 0 && SendPredictionSync())
            predictionSyncCountdown = -1;
        return true;
    }

    bool GameSession::SendPredictionSync() {
        proto::ClientMovementPredictionSyncPacket p;
        {
            std::lock_guard lk(attrMutex);
            const auto value = [&](const char* name, float fallback, bool required, bool& ok) {
                const auto it = ownAttributes.find(name);
                if (it == ownAttributes.end() || !std::isfinite(it->second)) {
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
            p.dataFlags = ownFlagWords;
            p.boundingBox.scale = ownScale;
            p.boundingBox.width = ownWidth;
            p.boundingBox.height = ownHeight;
        }
        p.entityUniqueId = uniqueId;
        p.isFlying = flying;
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
            a.runtimeEntityId = runtimeId;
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
                    u.heldItem = inventoryRaw[selected];
                }
                u.actionType = proto::TransactionUseItemActionType::BreakBlock;
                u.triggerType = proto::TransactionUseItemTriggerType::PlayerInput;
                u.blockPosition = {bx, by, bz};
                u.face = static_cast<uint8_t>(face);
                u.hotbarSlot = selected;
                u.hand = proto::TransactionUseItemHand::MainHand;
                u.playerPos = {lastAuthPos[0], lastAuthPos[1] + 1.62f, lastAuthPos[2]};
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
            std::lock_guard lock(pendingInputMutex);
            if (pendingBlockActions.size() < 64)
                pendingBlockActions.push_back({action, bx, by, bz, face, blockActionGroup});
        }
        return true;
    }

    void GameSession::QueueServerMotion(ServerMotion motion) {
        if (motion.poseChanged && !IsJava()) {
            motion.pos[0] = pose.x;
            motion.pos[1] = pose.y;
            motion.pos[2] = pose.z;
        }
        serverMotions.push_back(motion);
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
            Log("move", "queued_motion depth={} teleport={} correction={} stamped={} tick={} ground={}",
                serverMotions.size(), motion.teleport, motion.correction, motion.stampedVelocity, motion.tick,
                motion.onGround);
    }

    bool GameSession::TakeServerMotion(ServerMotion& out) {
        if (serverMotions.empty())
            return false;
        out = serverMotions.front();
        serverMotions.pop_front();
        return true;
    }

    bool GameSession::TakeVehicleCorrection(VehicleCorrection& out) {
        std::lock_guard lock(vehicleCorrectionMutex);
        if (vehicleCorrections.empty())
            return false;
        out = vehicleCorrections.front();
        vehicleCorrections.pop_front();
        return true;
    }

    void GameSession::SetPose(float x, float y, float z, float yaw, float pitch) {
        if (!movement::ValidPlayerPosition(x, y, z) || !std::isfinite(yaw) || !std::isfinite(pitch))
            return;

        pose.x = x;
        pose.y = y;
        pose.z = z;
        pose.yaw = yaw;
        pose.pitch = pitch;
        pose.headYaw = yaw;
        pose.known = true;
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
        r.runtimeEntityId = runtimeId;
        Log("bedrock", "respawn requested (client ready, runtime {})", runtimeId);
        Send(r);
    }

    bool GameSession::SendPlayerAction(uint32_t action, int bx, int by, int bz, int face) {
        if (IsJava())
            return SendJavaDig(action, bx, by, bz, face);
        proto::PlayerActionPacket p;
        p.runtimeEntityId = runtimeId;
        p.action = static_cast<proto::Action>(action);
        p.position = {bx, by, bz};
        p.resultPosition = p.position;
        p.face = face;
        Log("bedrock", "PlayerAction {} at ({},{},{})", action, bx, by, bz);
        return Send(p);
    }

}
