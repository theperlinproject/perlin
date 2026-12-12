#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    void GameSession::CancelConnect() noexcept {
        connectionState.cancelled.store(true, std::memory_order_release);
    }

    bool GameSession::Cancelled() const noexcept {
        return connectionState.cancelled.load(std::memory_order_acquire);
    }

    void GameSession::SetPackDirectory(const std::string& dir) {
        connectionState.packs.SetDirectory(dir);
    }

    std::vector<PackDownloader::PackFile> GameSession::ServerPackFiles() const {
        return connectionState.packs.Files();
    }

    bool GameSession::Transferring() const {
        return connectionState.transferring;
    }

    bool GameSession::FlatWorld() const {
        return worldState.flatWorld;
    }

    uint64_t GameSession::WorldSerial() const {
        return worldState.serial.load(std::memory_order_acquire);
    }

    bool GameSession::Hardcore() const {
        return worldState.hardcore;
    }

    GameSession::PlayerPose GameSession::GetPose() const {
        return motionState.pose;
    }

    uint64_t GameSession::GetRuntimeId() const {
        return motionState.runtimeId;
    }

    void GameSession::EndBlockActionTick() {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.blockActionGroup++;
    }

    bool GameSession::TakeBlockNamesLearned() {
        return blockNamesLearned.exchange(false);
    }

    bool GameSession::ServerAuthoritativeBlockBreaking() const {
        return serverAuthBreaking.load();
    }

    std::string GameSession::ServerBrand() const {
        std::lock_guard lock(brandMutex);
        return serverBrand;
    }

    bool GameSession::TakeFormClosed() {
        std::lock_guard lock(serverUi.mutex);
        return std::exchange(serverUi.formClosed, false);
    }

    GameSession::ScoreboardView GameSession::Scoreboard() const {
        return *ScoreboardSnapshot();
    }

    uint32_t GameSession::InputLocks() const {
        return playerState.inputLocks.load();
    }

    bool GameSession::IsImmobile() const {
        return playerState.immobile.load();
    }

    uint32_t GameSession::HiddenHud() const {
        return serverUi.hiddenHud.load();
    }

    std::optional<std::array<float, 3>> GameSession::OwnSeatOffset() const {
        std::lock_guard lock(playerState.attrMutex);
        return motionState.ownSeatOffset;
    }

    std::string GameSession::OwnNameTag() const {
        std::lock_guard lock(playerState.attrMutex);
        return playerState.ownNameTag;
    }

    bool GameSession::RidingAsDriver() const {
        return motionState.ridingDriver.load();
    }

    int GameSession::JavaPassengerIndex() const {
        return motionState.javaPassengerIndex.load();
    }

    int GameSession::JavaPassengerCount() const {
        return motionState.javaPassengerCount.load();
    }

    void GameSession::SetPredictedVehicle(uint64_t runtime) {
        motionState.predictedVehicleRuntime = runtime;
    }

    uint64_t GameSession::LastAuthTick() const {
        return motionState.authTick;
    }

    uint64_t GameSession::CorrectionCount() const {
        return motionState.correctionsReceived.load();
    }

    GameSession::CommandResult GameSession::LastCommandResult() const {
        std::lock_guard lock(serverUi.commandMutex);
        return serverUi.commandResult;
    }
}
