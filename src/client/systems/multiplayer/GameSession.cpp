#include "client/systems/multiplayer/GameSession.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/bedrock/ClientIdentity.hpp"

namespace perlin {
    GameSession::GameSession() : GameSession(BlockPalette::Instance()) {}

    GameSession::GameSession(BlockPalette& palette) : blockPalette(palette) {
        RegisterPacketHandlers();
        StartChunkWorker();
    }
    GameSession::~GameSession() {
        Retire();
    }

    const char* GameSession::PacketName(uint32_t id) {
        return proto::PacketName(id);
    }

    bool GameSession::Connect(const std::string& host, uint16_t port) {
        if (IsJava())
            return ConnectJava(host, port);
        return ConnectWithRetry(host, port, false);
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
        StopChunkWorker();
    }

    void GameSession::Disconnect() {
        connectionState.transferRequested = false;
        if (connectionState.transferThread.joinable() && !IsTransferWorker())
            connectionState.transferThread.join();
        state = State::Disconnected;
        if (JavaTransport())
            JavaTransport()->Close();
        StopBatchPipeline();
        bedrockSession.Disconnect();
        {
            std::lock_guard<std::mutex> lk(scriptMutex);
            scriptMessages.Clear();
        }
        entities.ClearServerAnimations();
        loadProgress.ResetNegotiation();
        SetEmbeddedPaused(false);
    }

    bool GameSession::CanUpdate() const {
        return !Cancelled() &&
               (!connectionState.transferring.load(std::memory_order_acquire) || IsTransferWorker());
    }

    void GameSession::Update() {
        if (!CanUpdate())
            return;
        std::lock_guard lock(connectionState.updateMutex);
        if (!CanUpdate())
            return;
        if (IsJava()) {
            UpdateJava();
            return;
        }
        if (connectionState.transferRequested && !connectionState.transferring && !IsTransferWorker()) {
            BeginTransfer();
            return;
        }
        UpdateBedrock();
    }
}
