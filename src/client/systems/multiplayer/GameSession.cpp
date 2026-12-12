#include "client/systems/multiplayer/GameSession.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/ClientIdentity.hpp"

namespace perlin {
    GameSession::GameSession() : GameSession(BlockPalette::Instance()) {}

    GameSession::GameSession(BlockPalette& palette) : blockPalette(palette) {
        RegisterPacketHandlers();
        StartChunkWorker();
    }
    GameSession::~GameSession() { Retire(); }

    const char* GameSession::PacketName(uint32_t id) {
        return proto::PacketName(id);
    }

    bool GameSession::Connect(const std::string& host, uint16_t port) {
        if (IsJava()) return ConnectJava(host, port);
        return ConnectWithRetry(host, port, false);
    }

    void GameSession::SetDisconnectInfo(int reason, const std::string& message, bool lost) {
        std::lock_guard<std::mutex> lk(disconnectMutex);
        if (disconnectInfo.happened && !lost)
            return;
        disconnectInfo.happened = true;
        disconnectInfo.reason = reason;
        disconnectInfo.message = message;
        disconnectInfo.connectionLost = lost;
    }

    void GameSession::Retire() {
        CancelConnect();
        Disconnect();
        if (authTask.valid()) authTask.wait();
        StopChunkWorker();
    }

    void GameSession::Disconnect() {
        transferRequested = false;
        if (transferThread.joinable() && !IsTransferWorker())
            transferThread.join();
        state = State::Disconnected;
        if (JavaTransport()) JavaTransport()->Close();
        StopBatchPipeline();
        bedrockSession.Disconnect();
        { std::lock_guard<std::mutex> lk(scriptMutex); scriptMessages.Clear(); }
        entities.ClearServerAnimations();
        cacheStatusSent = false;
        packsCompletedSent = false;
        lastRequestedChunkRadius = 0;
        SetEmbeddedPaused(false);
    }

    void GameSession::Update() {
        if (Cancelled() || (transferring.load(std::memory_order_acquire) && !IsTransferWorker()))
            return;
        std::lock_guard lock(updateMutex);
        if (Cancelled() || (transferring.load(std::memory_order_acquire) && !IsTransferWorker()))
            return;
        if (IsJava()) {
            UpdateJava();
            return;
        }
        if (transferRequested && !transferring && !IsTransferWorker()) {
            BeginTransfer();
            return;
        }
        UpdateBedrock();
    }
}
