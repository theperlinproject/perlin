#include "client/systems/multiplayer/GameSession.hpp"
#include "util/ThreadPool.hpp"
#include "util/Log.hpp"

#include <exception>
#include <mutex>
#include <thread>

namespace perlin {
    namespace {
        thread_local const bedrock::Session* transferOwner = nullptr;
        struct TransferScope {
            std::atomic<bool>& active;
            explicit TransferScope(const bedrock::Session* owner, std::atomic<bool>& active)
                : active(active) {
                transferOwner = owner;
            }
            ~TransferScope() {
                transferOwner = nullptr;
                active.store(false, std::memory_order_release);
            }
        };
    }

    bool bedrock::Session::IsTransferWorker() const {
        return transferOwner == this;
    }

    void bedrock::Session::BeginTransfer() {
        auto& connection = game.connectionState;

        connection.transferRequested = false;
        if (game.Cancelled())
            return;
        if (connection.transferThread.joinable())
            connection.transferThread.join();
        connection.transferring = true;
        const std::string host = connection.transferHost;
        const uint16_t port = connection.transferPort;
        try {
            connection.transferThread = std::thread([this, host, port] {
                NameThisThread("perlin-transfer");
                TransferScope scope(this, game.connectionState.transferring);
                try {
                    Log("bedrock", "transferring to {}:{}", host, port);
                    if (game.Cancelled())
                        return;
                    ResetForTransfer();
                    const bool connected = ConnectWithRetry(host, port, true);
                    if (!connected)
                        Log("bedrock", "transfer failed: {}", game.lastError);
                    else
                        Log("bedrock", "transfer complete");
                } catch (const std::exception& e) {
                    game.FailConnect(e.what());
                } catch (...) {
                    game.FailConnect("server transfer failed");
                }
            });
        } catch (...) {
            connection.transferring.store(false, std::memory_order_release);
            game.FailConnect("could not start server transfer worker");
        }
    }

    void bedrock::Session::ResetForTransfer() {
        auto& loading = game.loadProgress;
        auto& motion = game.motionState;

        StopBatchPipeline();
        game.scriptMessages.Clear();
        loading.grantedRadius.store(0);
        loading.viewRadiusChunks = 0;
        Disconnect();
        game.ResetWorldForDimension();
        game.entities.Clear();
        ResetNegotiation();
        game.SetEmbeddedPaused(false);
        loading.ResetSpawn();
        loading.initializedSent = false;
        loading.gotSpawn = false;
        motion.runtimeId = 0;
        motion.uniqueId = 0;
        game.ResetPlayerState();
        motion.pose = session::PlayerPose{};
        motion.haveLastAuthPos = false;
        loading.haveStartPos = false;
        game.ResetMovementProtocolState();
        game.worldState.dimAckPending = false;
        game.networkStats.diagLostLogged = false;
        loading.chunksReceived = 0;
        game.state = GameSession::State::Connecting;
    }
}
