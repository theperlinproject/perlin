#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    uint32_t GameSession::CommandsVersion() const {
        std::lock_guard<std::mutex> lk(serverUi.commandMutex);
        return serverUi.commandVersion;
    }

    std::vector<ui::CommandInfo> GameSession::Commands() const {
        std::lock_guard<std::mutex> lk(serverUi.commandMutex);
        return serverUi.commands;
    }

    std::vector<GameSession::TabPlayer> GameSession::PlayerList() const {
        std::lock_guard<std::mutex> lk(serverUi.tabMutex);
        return serverUi.tabPlayers;
    }

    std::pair<std::string, std::string> GameSession::JavaTabDecoration() const {
        std::lock_guard lock(serverUi.tabMutex);
        return {serverUi.javaTabHeader, serverUi.javaTabFooter};
    }

    std::vector<GameSession::TabPlayer> GameSession::JavaTabPlayers() const {
        auto players = PlayerList();
        std::lock_guard lock(serverUi.mutex);
        auto key = [&](const TabPlayer& p) {
            auto* team = javaPlay.teams.Find(p.name);
            return std::tuple(p.javaGameMode == 3, team ? team->id : std::string{}, p.name);
        };
        std::ranges::stable_sort(players, [&](const auto& a, const auto& b) {
            return key(a) < key(b);
        });
        for (auto& p : players)
            if (!p.javaDisplayName)
                p.javaDisplayName = javaPlay.teams.Format(p.name);
        return players;
    }

    std::vector<std::string> GameSession::PlayerNames() const {
        std::lock_guard lock(serverUi.tabMutex);
        std::vector<std::string> names;
        names.reserve(serverUi.tabPlayers.size() + javaPlay.state1201.completions.size());

        for (const auto& player : serverUi.tabPlayers)
            names.push_back(player.name);

        names.insert(names.end(), javaPlay.state1201.completions.begin(),
                     javaPlay.state1201.completions.end());
        return names;
    }

    bool GameSession::DeathPending() const {
        std::lock_guard<std::mutex> lk(playerState.deathMutex);
        return playerState.deathPending;
    }

    void GameSession::ClearDeath() {
        std::lock_guard<std::mutex> lk(playerState.deathMutex);
        playerState.deathPending = false;
    }

    std::string GameSession::DeathCause() const {
        std::lock_guard<std::mutex> lk(playerState.deathMutex);
        return playerState.deathCause;
    }

    bool GameSession::HaveBlockPos() const {
        return loadProgress.haveBlockPos;
    }

    bool GameSession::IsEmbeddedPaused() const {
        return worldState.embeddedPaused.load();
    }

    GameSession::ScreenAnimation GameSession::TakeScreenAnimation() {
        std::lock_guard<std::mutex> lk(worldState.settingsMutex);
        return std::exchange(worldState.screenAnimation, ScreenAnimation{});
    }

    bool GameSession::TakeCreditsRequest() {
        return worldState.creditsRequested.exchange(false);
    }

    GameSession::AdventureSettings GameSession::Adventure() const {
        std::lock_guard<std::mutex> lk(worldState.settingsMutex);
        return worldState.adventure;
    }

    GameSession::WorldSettings GameSession::World() const {
        std::lock_guard<std::mutex> lk(worldState.settingsMutex);
        return worldState.settings;
    }

    int GameSession::OwnPermission() const {
        std::lock_guard<std::mutex> lk(serverUi.tabMutex);
        const auto it = serverUi.permByUid.find(motionState.uniqueId);
        return it == serverUi.permByUid.end() ? -1 : it->second;
    }

    int GameSession::DimensionId() const {
        return worldState.dimensionId;
    }

    bool GameSession::DimensionChanging() const {
        return worldState.dimAckPending.load();
    }

    uint32_t GameSession::HurtCount() const {
        return playerState.hurtCounter.load();
    }

    GameSession::HurtSource GameSession::LatestHurtSource() const {
        std::lock_guard lock(playerState.hurtMutex);
        return playerState.hurtSource;
    }

    float GameSession::RainTarget() const {
        return worldState.rainTarget;
    }

    float GameSession::ThunderTarget() const {
        return worldState.thunderTarget;
    }

    void GameSession::GetBlockPos(int out[3]) const {
        out[0] = loadProgress.lastBlockPos[0];
        out[1] = loadProgress.lastBlockPos[1];
        out[2] = loadProgress.lastBlockPos[2];
    }

    bool GameSession::GetSpawn(float out[3]) const {
        if (!motionState.pose.known)
            return false;
        out[0] = motionState.pose.x;
        out[1] = motionState.pose.y;
        out[2] = motionState.pose.z;
        return true;
    }

    void GameSession::SetPacketHandler(PacketHandler h) {
        observers.onPacket = std::move(h);
    }

    void GameSession::SetDroppedPackets(std::vector<uint32_t> ids) {
        std::lock_guard<std::mutex> lk(observers.dropMutex);
        observers.dropped.assign(ids.begin(), ids.end());
        observers.dropActive.store(!observers.dropped.empty(), std::memory_order_release);
    }

    std::vector<std::pair<uint32_t, uint32_t>> GameSession::PacketCounts() {
        const auto counts = networkStats.PacketCounts();
        std::vector<std::pair<uint32_t, uint32_t>> out;
        out.reserve(counts.size());
        for (const auto& [id, count] : counts)
            out.emplace_back(id, static_cast<uint32_t>(count));
        return out;
    }

    bool GameSession::SendRaw(uint32_t id, const std::vector<uint8_t>& body) {
        const net::context::ScopedSettings codecScope(PacketCodecSettings());
        return Transmit(id, body, true);
    }

    void GameSession::SetDroppedOutgoing(std::vector<uint32_t> ids) {
        std::lock_guard<std::mutex> lk(observers.dropMutex);
        observers.droppedOut.assign(ids.begin(), ids.end());
        observers.dropOutActive.store(!observers.droppedOut.empty(), std::memory_order_release);
    }

    void GameSession::SetRecordTap(RecordTap t) {
        std::lock_guard<std::mutex> lk(observers.tapMutex);
        observers.recordTap = std::move(t);
        observers.tapActive.store(static_cast<bool>(observers.recordTap), std::memory_order_release);
    }
}
