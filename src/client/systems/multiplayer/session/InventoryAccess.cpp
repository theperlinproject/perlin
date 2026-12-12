#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    bool GameSession::IsCraftAddr(int a) {
        return (a >= kInvCraft0 && a < kInvOutput) || (a >= kInvWork0 && a < kInvSlots);
    }

    std::vector<GameSession::LocatorWaypoint> GameSession::GetLocatorWaypoints() const {
        std::lock_guard lock(serverUi.locatorMutex);
        return serverUi.locatorWaypoints;
    }

    std::map<int64_t, std::optional<glm::vec3>> GameSession::GetTrackedPlayerLocations() const {
        std::lock_guard lock(serverUi.locatorMutex);
        return serverUi.trackedPlayerLocations;
    }

    EquipmentSnapshot<GameSession::ItemStackInfo> GameSession::GetEquipment() const {
        std::lock_guard lock(statusMutex);
        return CopyEquipment<ItemStackInfo>(inventory);
    }

    std::array<GameSession::ItemStackInfo, 4> GameSession::GetArmor() const {
        std::lock_guard lock(statusMutex);
        return CopyArmor<ItemStackInfo>(inventory);
    }

    GameSession::ItemStackInfo GameSession::GetArmorItem(unsigned slot) const {
        std::lock_guard lock(statusMutex);
        return slot < 4 ? inventory.armor[slot] : ItemStackInfo{};
    }

    int64_t GameSession::InventoryHorseEntity() const {
        std::lock_guard lock(statusMutex);
        return inventory.horseEntity;
    }

    void GameSession::SetUseOffhand(bool v) {
        useOffhand = v;
    }

    bool GameSession::UsingOffhand() const {
        return useOffhand.load();
    }

    void GameSession::SetAttackOffhand(bool v) {
        attackOffhand = v;
    }

    int64_t GameSession::RidingUid() const {
        return motionState.ridingUid.load();
    }

    int64_t GameSession::SelfUid() const {
        return motionState.uniqueId;
    }

    bool GameSession::WorkbenchOpen() const {
        std::lock_guard lock(statusMutex);
        return inventoryState.workbenchOpen;
    }

    bool GameSession::ChestOpen() const {
        std::lock_guard lock(statusMutex);
        return inventory.chestOpen || inventory.furnaceKind >= 0;
    }

    bool GameSession::HorseOpen() const {
        std::lock_guard lock(statusMutex);
        return inventory.horseOpen;
    }

    bool GameSession::InventoryIsOpen() const {
        std::lock_guard lock(statusMutex);
        return inventoryState.inventoryOpen;
    }

    CameraEffects& GameSession::Camera() {
        return cameraEffects;
    }

    java::BorderBounds GameSession::JavaBorder() const {
        std::lock_guard lock(worldExtraMutex);
        return javaPlay.border.Bounds(java::WorldBorder::Clock::now());
    }

    std::map<std::string, int32_t> GameSession::JavaStatistics() const {
        std::lock_guard lock(worldExtraMutex);
        return javaPlay.statistics;
    }

    std::string GameSession::JavaServerBrand() const {
        std::lock_guard lock(worldExtraMutex);
        return javaPlay.plugins.brand;
    }

    uint64_t GameSession::JavaCameraEntity() const {
        return javaPlay.cameraEntity.load();
    }

    Level& GameSession::NetLevel() {
        return netLevel;
    }

    BlockEntityStore& GameSession::BlockEntities() {
        return blockEntities;
    }

    const BlockEntityStore& GameSession::BlockEntities() const {
        return blockEntities;
    }

    bool GameSession::HasSpawn() const {
        return loadProgress.gotSpawn;
    }

    int GameSession::ChunksReceived() const {
        return loadProgress.chunksReceived;
    }

    java::Connection* GameSession::JavaTransport() const {
        return javaSession ? javaSession->Transport() : nullptr;
    }

    proto::Vec3F GameSession::HeadPos(const float fallback[3]) const {
        if (!motionState.haveLastAuthPos)
            return {fallback[0], fallback[1], fallback[2]};
        return {motionState.lastAuthHead[0], motionState.lastAuthHead[1], motionState.lastAuthHead[2]};
    }

    net::context::Settings GameSession::PacketCodecSettings() const {
        return {connectionState.serverProtocol.load(std::memory_order_relaxed),
                connectionState.shieldItemId.load(std::memory_order_relaxed)};
    }
}
