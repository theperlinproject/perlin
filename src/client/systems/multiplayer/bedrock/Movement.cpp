#include "client/systems/multiplayer/GameSession.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <optional>

namespace perlin {
    using proto::PlayerAuthInputPacket;

    bool bedrock::Interactions::SendMove(const movement::MoveInput& input) {
        auto& motion = game.motionState;

        const net::context::ScopedSettings codecScope(game.PacketCodecSettings());
        if (!game.loadProgress.Initialized() || !movement::ValidMoveInput(input))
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

        std::vector<movement::BlockActionData> actions;
        if (input.hasBlockAction)
            actions.push_back(input.blockAction);
        size_t pendingFlagCount = 0, pendingActionCount = 0;
        uint64_t inputEpoch = 0, teleportSerial = 0;
        bool acknowledgeTeleport = false;
        {
            std::lock_guard lock(motion.pendingInputMutex);
            inputEpoch = motion.movementInputEpoch;
            pendingFlagCount = motion.pendingInputFlags.size();
            for (uint32_t id : motion.pendingInputFlags)
                add(id);
            acknowledgeTeleport = motion.pendingTeleportAck;
            teleportSerial = motion.pendingTeleportSerial;
            if (acknowledgeTeleport)
                add(InputFlag::HandledTeleport);
            if (!motion.pendingBlockActions.empty()) {
                const uint32_t group = motion.pendingBlockActions.front().group;
                for (const auto& action : motion.pendingBlockActions) {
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

        PlayerAuthInputPacket packet;
        packet.pitch = input.pitch;
        packet.yaw = input.yaw;
        packet.position = {input.position[0], input.position[1] + input.eyeHeight, input.position[2]};
        packet.moveVector = {mx, mz};
        packet.headYaw = input.yaw;
        packet.inputData.reserve(inputFlags.size());
        for (uint32_t id : inputFlags)
            packet.inputData.push_back(static_cast<proto::InputData>(id));
        packet.inputMode = static_cast<proto::PlayerAuthInputPacketInputMode>(input.device);
        packet.playMode = proto::PlayerAuthInputPacketPlayMode::Normal;
        packet.interactionModel =
            static_cast<proto::PlayerAuthInputPacketInteractionModel>(input.interaction);
        packet.interactRotation = {input.pitch, input.yaw};
        packet.tick = motion.authTick + 1;
        packet.delta = {input.delta[0], input.delta[1], input.delta[2]};
        if (hasAction) {
            std::vector<proto::PlayerAuthInputPacketBlockActionEntry> entries;
            entries.reserve(actions.size());
            for (const movement::BlockActionData& action : actions) {
                proto::PlayerAuthInputPacketBlockActionEntry entry;
                entry.action = static_cast<proto::Action>(action.action);
                entry.position = {action.x, action.y, action.z};
                entry.face = action.face;
                entries.push_back(entry);
            }
            packet.blockAction = std::move(entries);
        }
        if (input.predictedVehicle) {
            packet.vehicleRotation = proto::Vec2F{(*input.vehicleRotation)[0], (*input.vehicleRotation)[1]};
            packet.predictedVehicle = *input.predictedVehicle;
        }
        packet.analogueMoveVector = {input.analogX, input.analogZ};
        if (input.cameraOrientation) {
            const auto& direction = *input.cameraOrientation;
            packet.cameraOrientation = {direction[0], direction[1], direction[2]};
        } else {
            packet.cameraOrientation = {-std::sin(yaw) * cp, -std::sin(pitch), std::cos(yaw) * cp};
        }
        {
            float rx = input.rawX, rz = input.rawZ;
            const float rl = rx * rx + rz * rz;
            if (rl > 1.0f) {
                const float inv = 1.0f / std::sqrt(rl);
                rx *= inv;
                rz *= inv;
            }
            packet.rawMoveVector = {rx, rz};
        }
        std::vector<uint8_t> body;
        if (!net::EncodeChecked(packet, body)) {
            Log("net", "refusing to send malformed PlayerAuthInput");
            return false;
        }
        // Ticks identify simulated frames, including frames whose transport
        // fails. Pending acknowledgments/actions belong to accepted sends.
        motion.authTick = packet.tick;
        if (!game.bedrockSession.Transmit(PlayerAuthInputPacket::kId, body, true))
            return false;
        {
            std::lock_guard lock(motion.pendingInputMutex);
            if (inputEpoch != motion.movementInputEpoch)
                return false;
            motion.pendingInputFlags.erase(motion.pendingInputFlags.begin(),
                                           motion.pendingInputFlags.begin() + pendingFlagCount);
            for (size_t i = 0; i < pendingActionCount; ++i)
                motion.pendingBlockActions.pop_front();
            if (acknowledgeTeleport && teleportSerial == motion.pendingTeleportSerial)
                motion.pendingTeleportAck = false;
            std::copy(std::begin(input.position), std::end(input.position), std::begin(motion.lastAuthPos));
            motion.lastAuthHead[0] = packet.position.x;
            motion.lastAuthHead[1] = packet.position.y;
            motion.lastAuthHead[2] = packet.position.z;
            motion.haveLastAuthPos = true;
        }
        if (motion.movePacketsSent < 3 || motion.movePacketsSent % 200 == 0)
            Log("move", "input #{} tick={} eye=({},{},{}) move=({},{}) flags={}", motion.movePacketsSent,
                packet.tick, packet.position.x, packet.position.y, packet.position.z, packet.moveVector.x,
                packet.moveVector.z, packet.inputData.size());
        motion.movePacketsSent++;
        TickPredictionSync();
        return true;
    }

    void bedrock::Interactions::TickPredictionSync() {
        auto& remaining = game.playerState.predictionSyncCountdown;
        if (remaining < 0)
            return;
        if (remaining > 0)
            --remaining;

        // Leave the counter at zero until the server supplies all required attributes and the send succeeds.
        if (remaining == 0 && SendPredictionSync())
            remaining = -1;
    }

    bool bedrock::Interactions::SendPredictionSync() {
        proto::ClientMovementPredictionSyncPacket packet;
        {
            const auto& player = game.playerState;
            std::lock_guard lock(player.attrMutex);
            const auto attribute = [&](const char* name) -> std::optional<float> {
                const auto found = player.ownAttributes.find(name);
                if (found == player.ownAttributes.end() || !std::isfinite(found->second))
                    return std::nullopt;
                return found->second;
            };
            const auto required = [&](const char* name, float& output) {
                const auto value = attribute(name);
                if (!value)
                    return false;
                output = *value;
                return true;
            };
            if (!required("minecraft:movement", packet.movementSpeed) ||
                !required("minecraft:underwater_movement", packet.underwaterMovementSpeed) ||
                !required("minecraft:lava_movement", packet.lavaMovementSpeed) ||
                !required("minecraft:horse.jump_strength", packet.jumpStrength) ||
                !required("minecraft:health", packet.health) ||
                !required("minecraft:player.hunger", packet.hunger))
                return false;

            packet.unknownAttribute1 = attribute("minecraft:friction_modifier").value_or(1.0f);
            packet.unknownAttribute2 = attribute("minecraft:bounciness").value_or(0.0f);
            packet.unknownAttribute3 = attribute("minecraft:air_drag_modifier").value_or(1.0f);
            packet.dataFlags = player.ownFlagWords;
            packet.boundingBox.scale = player.ownScale;
            packet.boundingBox.width = player.ownWidth;
            packet.boundingBox.height = player.ownHeight;
        }
        packet.entityUniqueId = game.motionState.uniqueId;
        // Prediction sync has always sent this bit clear, independently of flight permissions.
        packet.isFlying = false;
        Log("move", "prediction sync");
        return game.Send(packet);
    }

    bool bedrock::Interactions::SendBreakAction(uint32_t action, int bx, int by, int bz, int face) {
        auto& motion = game.motionState;

        if (!game.ServerAuthoritativeBlockBreaking()) {
            if (action == 26 || action == 27)
                return true;
            proto::PlayerActionPacket actionPacket;
            actionPacket.runtimeEntityId = motion.runtimeId;
            actionPacket.action = static_cast<proto::Action>(action);
            actionPacket.position = {bx, by, bz};
            actionPacket.resultPosition = {0, 0, 0};
            actionPacket.face = face;
            const bool ok = game.Send(actionPacket);
            if (action == 2)
                SendBreakTransaction(bx, by, bz, face);
            return ok;
        }
        {
            std::lock_guard lock(motion.pendingInputMutex);
            if (motion.pendingBlockActions.size() < 64)
                motion.pendingBlockActions.push_back({action, bx, by, bz, face, motion.blockActionGroup});
        }
        return true;
    }

    bool bedrock::Interactions::RequestRespawn() {
        proto::RespawnPacket respawn;
        respawn.position = {0, 0, 0};
        respawn.state = 2;
        respawn.runtimeEntityId = game.motionState.runtimeId;
        Log("bedrock", "respawn requested (client ready, runtime {})", game.motionState.runtimeId);
        return game.Send(respawn);
    }

    bool bedrock::Interactions::SendPlayerAction(uint32_t action, int bx, int by, int bz, int face) {
        proto::PlayerActionPacket packet;
        packet.runtimeEntityId = game.motionState.runtimeId;
        packet.action = static_cast<proto::Action>(action);
        packet.position = {bx, by, bz};
        packet.resultPosition = packet.position;
        packet.face = face;
        Log("bedrock", "PlayerAction {} at ({},{},{})", action, bx, by, bz);
        return game.Send(packet);
    }

    void bedrock::Interactions::SendBreakTransaction(int bx, int by, int bz, int face) {
        auto& motion = game.motionState;

        proto::InventoryTransactionPacket packet;
        packet.transaction.transactionType = proto::TransactionTransactionType::ItemUse;
        proto::TransactionUseItem use;
        int selected = 0;
        {
            std::lock_guard lock(game.statusMutex);
            selected = std::clamp(game.inventory.selected, 0, 8);
            use.heldItem = game.inventoryState.inventoryRaw[selected];
        }
        use.actionType = proto::TransactionUseItemActionType::BreakBlock;
        use.triggerType = proto::TransactionUseItemTriggerType::PlayerInput;
        use.blockPosition = {bx, by, bz};
        use.face = static_cast<uint8_t>(face);
        use.hotbarSlot = selected;
        use.hand = proto::TransactionUseItemHand::MainHand;
        use.playerPos = {motion.lastAuthPos[0], motion.lastAuthPos[1] + 1.62f, motion.lastAuthPos[2]};
        use.clickPos = {0.5f, 0.5f, 0.5f};
        bool loaded = false;
        const uint16_t id = game.netLevel.GetBlock(bx, by, bz, loaded);
        use.blockRuntimeId = loaded ? static_cast<uint32_t>(game.blockPalette.RuntimeId(id)) : 0;
        use.clientPrediction = proto::TransactionUseItemClientPrediction::Success;
        packet.transaction.transactionData = use;
        game.Send(packet);
    }

    bool bedrock::Interactions::StopSleeping() {
        return SendPlayerAction(6, 0, 0, 0, 0);
    }

    void bedrock::Interactions::QueueMotion(perlin::session::ServerMotion motion) {
        if (motion.poseChanged) {
            motion.pos[0] = game.motionState.pose.x;
            motion.pos[1] = game.motionState.pose.y;
            motion.pos[2] = game.motionState.pose.z;
        }
        game.QueueServerMotion(motion);
    }

}
