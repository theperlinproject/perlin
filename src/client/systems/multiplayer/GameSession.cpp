#include "client/systems/multiplayer/GameSession.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/bedrock/ClientIdentity.hpp"

namespace perlin {
    GameSession::GameSession() : GameSession(BlockPalette::Instance()) {}

    GameSession::GameSession(BlockPalette& palette) : blockPalette(palette) {
        bedrock::Handlers::Bind(*this);
        chunkPipeline.Start();
    }

    GameSession::~GameSession() {
        Retire();
    }

    const session::LocalPlayerState& GameSession::Player() const {
        return playerState;
    }

    const session::WorldState& GameSession::World() const {
        return worldState;
    }

    const session::ServerUiState& GameSession::ServerUi() const {
        return serverUi;
    }

    const session::MovementState& GameSession::Movement() const {
        return motionState;
    }

    const session::LoadingProgress& GameSession::Loading() const {
        return loadProgress;
    }

    session::PlayerActions& GameSession::Actions() {
        if (IsJava())
            return javaPlayer;
        return bedrockPlayer;
    }

    const char* GameSession::PacketName(uint32_t id) {
        return proto::PacketName(id);
    }

    bool GameSession::Connect(const std::string& host, uint16_t port) {
        if (IsJava())
            return javaPlay.Connect(host, port);
        return bedrockSession.ConnectWithRetry(host, port, false);
    }

    void GameSession::SetDisconnectInfo(int reason, const std::string& message, bool lost) {
        std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
        if (connectionState.disconnectInfo.happened && !lost)
            return;
        connectionState.disconnectInfo.happened = true;
        connectionState.disconnectInfo.reason = reason;
        connectionState.disconnectInfo.message = message;
        connectionState.disconnectInfo.connectionLost = lost;
    }

    void GameSession::Retire() {
        CancelConnect();
        Disconnect();
        if (connectionState.authTask.valid())
            connectionState.authTask.wait();
        chunkPipeline.Stop();
    }

    void GameSession::Disconnect() {
        connectionState.transferRequested = false;
        if (connectionState.transferThread.joinable() && !bedrockSession.IsTransferWorker())
            connectionState.transferThread.join();
        state = State::Disconnected;
        if (javaPlay.Transport())
            javaPlay.Transport()->Close();
        bedrockSession.StopBatchPipeline();
        bedrockSession.Disconnect();
        scriptMessages.Clear();
        entities.ClearServerAnimations();
        bedrockSession.ResetNegotiation();
        SetEmbeddedPaused(false);
    }

    bool GameSession::CanUpdate() const {
        return !Cancelled() && (!connectionState.transferring.load(std::memory_order_acquire) ||
                                bedrockSession.IsTransferWorker());
    }

    void GameSession::Update() {
        if (!CanUpdate())
            return;
        std::lock_guard lock(connectionState.updateMutex);
        if (!CanUpdate())
            return;
        if (IsJava()) {
            javaPlay.Update();
            return;
        }
        if (connectionState.transferRequested && !connectionState.transferring &&
            !bedrockSession.IsTransferWorker()) {
            bedrockSession.BeginTransfer();
            return;
        }
        bedrockSession.Update();
    }

    bool GameSession::IsJava1122() const {
        return javaSession && javaSession->Protocol() == java::Version::Release1122;
    }

    bool GameSession::IsJava() const {
        return static_cast<bool>(javaSession);
    }

    void GameSession::SelectJavaVersion(java::Version version) {
        // A session's protocol must not change after its connection has started.
        if (state != State::Disconnected || javaPlay.Transport())
            return;
        if (auto selected = java::session::Create(version)) {
            chunkPipeline.Stop();
            javaSession = std::move(selected);
            javaPlay.modern = version == java::Version::Release1201;
        }
    }

    bool GameSession::RequestReconnect() {
        if (IsJava() || connectionState.lastHost.empty() || connectionState.transferring ||
            (bedrockSession.net && bedrockSession.net->IsLocalLoopback()))
            return false;
        connectionState.transferHost = connectionState.lastHost;
        connectionState.transferPort = connectionState.lastPort;
        {
            std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
            connectionState.disconnectInfo = DisconnectInfo{};
        }
        connectionState.transferRequested = true;
        return true;
    }

    net::context::Settings GameSession::PacketCodecSettings() const {
        return {connectionState.serverProtocol.load(std::memory_order_relaxed),
                connectionState.shieldItemId.load(std::memory_order_relaxed)};
    }

    void GameSession::CancelConnect() noexcept {
        connectionState.cancelled.store(true, std::memory_order_release);
    }

    bool GameSession::Cancelled() const noexcept {
        return connectionState.cancelled.load(std::memory_order_acquire);
    }

    void GameSession::SetPackDirectory(const std::string& dir) {
        bedrockSession.packs.SetDirectory(dir);
    }

    std::vector<PackDownloader::PackFile> GameSession::ServerPackFiles() const {
        return bedrockSession.packs.Files();
    }

    bool GameSession::Transferring() const {
        return connectionState.transferring;
    }

    std::string GameSession::ServerBrand() const {
        std::lock_guard lock(bedrockSession.brandMutex);
        return bedrockSession.serverBrand;
    }

    std::string GameSession::ServerAddress() const {
        return connectionState.serverAddress;
    }

    std::string GameSession::GameVersion() const {
        return connectionState.gameVersion;
    }

    GameSession::State GameSession::GetState() const {
        return state;
    }

    PackDownloader::Progress GameSession::PackProgress() const {
        return bedrockSession.packs.GetProgress();
    }

    std::string GameSession::LastError() const {
        return lastError;
    }

    GameSession::DisconnectInfo GameSession::GetDisconnectInfo() const {
        std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
        return connectionState.disconnectInfo;
    }

    int GameSession::ServerProtocol() const {
        return connectionState.serverProtocol;
    }

    const std::string& GameSession::PlayerName() const {
        return playerName;
    }

    void GameSession::SetPlayerName(const std::string& name) {
        playerName = name.empty() ? std::string("Perlin") : name;
    }

    void GameSession::SetNetherNetSignaling(SignalingRoute route) {
        signalingRoute = route;
    }

    void GameSession::FailConnect(std::string error) {
        lastError = std::move(error);
        state = State::Failed;
    }

    void GameSession::SetInjectedTransport(std::unique_ptr<Transport> transport) {
        bedrockSession.injectedTransport = std::move(transport);
    }

    void GameSession::SetFriendLease(std::shared_ptr<friendworld::Lease> lease) {
        connectionState.friendLease = std::move(lease);
    }

    void GameSession::SetSkin(LoadedSkin loaded) {
        skin = std::move(loaded);
    }

    const LoadedSkin& GameSession::Skin() const {
        return skin;
    }

    void GameSession::SetAccount(std::shared_ptr<xbox::Account> a, std::string loginKey) {
        account = std::move(a);
        connectionState.accountKey = std::move(loginKey);
    }

    void GameSession::SetEmbeddedAccountCacheKey(std::string loginKey) {
        SetAccount(nullptr, std::move(loginKey));
    }

    void GameSession::SetJoinOlderServers(bool on) {
        connectionState.joinOlderServers = on;
    }

    void GameSession::SetProtocolOverride(int protocol, std::string version) {
        connectionState.protocolOverride = protocol;
        connectionState.versionOverride = std::move(version);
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

    uint64_t GameSession::PacketsReceived() const {
        return networkStats.ReceiveTotals().packets;
    }
}
