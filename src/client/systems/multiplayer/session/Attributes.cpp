#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    float GameSession::MovementSpeedAttribute() const {
        std::lock_guard lock(playerState.attrMutex);
        const auto it = playerState.ownAttributes.find("minecraft:movement");
        return it == playerState.ownAttributes.end() ? 0.1f : it->second;
    }

    GameSession::MovementAttributeState GameSession::CaptureMovementAttribute() const {
        std::lock_guard lock(playerState.attrMutex);
        return playerState.movementState;
    }

    std::array<bool, 4> GameSession::MovementAttributePresence() const {
        std::lock_guard lock(playerState.attrMutex);
        return {playerState.ownAttributes.contains("minecraft:movement"),
                playerState.ownAttributes.contains("minecraft:underwater_movement"),
                playerState.ownAttributes.contains("minecraft:lava_movement"),
                playerState.ownAttributes.contains("minecraft:air_drag_modifier")};
    }

    bool GameSession::IsMovementAttribute(std::string_view name) {
        return name == "minecraft:movement" || name == "minecraft:underwater_movement" ||
               name == "minecraft:lava_movement" || name == "minecraft:air_drag_modifier";
    }

    std::vector<GameSession::AttributeUpdate> GameSession::TakeAttributeUpdates() {
        std::lock_guard lock(playerState.attrMutex);
        std::vector<AttributeUpdate> updates;
        updates.swap(playerState.pendingAttributeUpdates);
        return updates;
    }

    std::vector<GameSession::FreezeUpdate> GameSession::TakeFreezeUpdates() {
        std::lock_guard lock(playerState.attrMutex);
        std::vector<FreezeUpdate> updates;
        updates.swap(playerState.freezeUpdates);
        return updates;
    }

    std::optional<proto::PlayerAttributesEntry> GameSession::MovementAttribute() const {
        std::lock_guard lock(playerState.attrMutex);
        return playerState.movementAttribute;
    }

    bool GameSession::ServerSprinting() const {
        std::lock_guard lock(playerState.attrMutex);
        return (playerState.ownFlagWords[0] & proto::FlagsMetadataFlags1::Sprinting) != 0;
    }

    bool GameSession::ServerSwimming() const {
        std::lock_guard lock(playerState.attrMutex);
        return (playerState.ownFlagWords[0] & proto::FlagsMetadataFlags1::Swimming) != 0;
    }

    std::array<float, 2> GameSession::ActorSize() const {
        std::lock_guard lock(playerState.attrMutex);
        return {playerState.ownWidth * playerState.ownScale, playerState.ownHeight * playerState.ownScale};
    }

    float GameSession::OwnScale() const {
        std::lock_guard lock(playerState.attrMutex);
        return playerState.ownScale;
    }

    float GameSession::UnderwaterMovementSpeedAttribute() const {
        std::lock_guard lock(playerState.attrMutex);
        const auto it = playerState.ownAttributes.find("minecraft:underwater_movement");
        return it == playerState.ownAttributes.end() ? 0.02f : it->second;
    }

    float GameSession::LavaMovementSpeedAttribute() const {
        std::lock_guard lock(playerState.attrMutex);
        const auto it = playerState.ownAttributes.find("minecraft:lava_movement");
        return it == playerState.ownAttributes.end() ? 0.02f : it->second;
    }

    std::optional<float> GameSession::AirDragAttribute() const {
        std::lock_guard lock(playerState.attrMutex);
        const auto it = playerState.ownAttributes.find("minecraft:air_drag_modifier");
        return it == playerState.ownAttributes.end() ? std::nullopt : std::optional<float>(it->second);
    }

    void GameSession::ArmPredictionSync() {
        if (playerState.predictionSyncCountdown < 0)
            playerState.predictionSyncCountdown = 200;
    }

    bool GameSession::Initialized() const {
        return loadProgress.initializedSent && !loadProgress.spawnPlacementPending.load();
    }

    void GameSession::NoteBrokenSupport(int x, int y, int z, std::vector<std::pair<int, uint16_t>> above) {
        std::lock_guard lock(blockChanges.supportMutex);
        blockChanges.brokenSupports.push_back({x, y, z, std::move(above), std::chrono::steady_clock::now()});
    }

    void GameSession::QueueInputFlag(uint32_t flag) {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.pendingInputFlags.push_back(flag);
    }

    std::vector<GameSession::ScriptMessage> GameSession::TakeScriptMessages() {
        std::lock_guard<std::mutex> lk(scriptMutex);
        return scriptMessages.Take();
    }

    float GameSession::TransportPingMs() const {
        return networkStats.transportPingMs.load(std::memory_order_relaxed);
    }

    uint64_t GameSession::PacketsSent() const {
        return networkStats.txPackets;
    }

    uint64_t GameSession::BytesSent() const {
        return networkStats.txBytes;
    }

    uint64_t GameSession::BytesReceived() const {
        return networkStats.ReceiveTotals().bytes;
    }

    std::vector<std::string> GameSession::ItemNameList() {
        std::lock_guard<std::mutex> lk(statusMutex);
        std::vector<std::string> out;
        out.reserve(inventoryState.itemNames.size());
        for (const auto& [id, name] : inventoryState.itemNames)
            out.push_back(name);
        return out;
    }

    uint64_t GameSession::PacketsReceived() const {
        return networkStats.ReceiveTotals().packets;
    }
}
