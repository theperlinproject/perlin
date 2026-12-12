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

#include "network/bedrock/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/bedrock/LoginClaims.hpp"
#include "network/bedrock/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/bedrock/BatchCodec.hpp"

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
    namespace {
        thread_local const GameSession* transferOwner = nullptr;
        struct TransferScope {
            std::atomic<bool>& active;
            explicit TransferScope(const GameSession* owner, std::atomic<bool>& active) : active(active) {
                transferOwner = owner;
            }
            ~TransferScope() {
                transferOwner = nullptr;
                active.store(false, std::memory_order_release);
            }
        };
    }

    bool GameSession::IsTransferWorker() const {
        return transferOwner == this;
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

    void GameSession::BeginTransfer() {
        connectionState.transferRequested = false;
        if (Cancelled())
            return;
        if (connectionState.transferThread.joinable())
            connectionState.transferThread.join();
        connectionState.transferring = true;
        const std::string host = connectionState.transferHost;
        const uint16_t port = connectionState.transferPort;
        try {
            connectionState.transferThread = std::thread([this, host, port] {
                NameThisThread("perlin-transfer");
                TransferScope scope(this, connectionState.transferring);
                try {
                    Log("bedrock", "transferring to {}:{}", host, port);
                    if (Cancelled())
                        return;
                    ResetForTransfer();
                    const bool connected = ConnectWithRetry(host, port, true);
                    if (!connected)
                        Log("bedrock", "transfer failed: {}", lastError);
                    else
                        Log("bedrock", "transfer complete");
                } catch (const std::exception& e) {
                    FailConnect(e.what());
                } catch (...) {
                    FailConnect("server transfer failed");
                }
            });
        } catch (...) {
            connectionState.transferring.store(false, std::memory_order_release);
            FailConnect("could not start server transfer worker");
        }
    }

    void GameSession::ResetForTransfer() {
        StopBatchPipeline();
        {
            std::lock_guard<std::mutex> lk(scriptMutex);
            scriptMessages.Clear();
        }
        loadProgress.grantedRadius.store(0);
        loadProgress.viewRadiusChunks = 0;
        bedrockSession.Disconnect();
        ResetWorldForDimension();
        entities.Clear();
        loadProgress.ResetNegotiation();
        SetEmbeddedPaused(false);
        loadProgress.ResetSpawn();
        loadProgress.initializedSent = false;
        loadProgress.gotSpawn = false;
        motionState.runtimeId = 0;
        motionState.uniqueId = 0;
        ResetPlayerState();
        motionState.pose = PlayerPose{};
        motionState.haveLastAuthPos = false;
        loadProgress.haveStartPos = false;
        ResetMovementProtocolState();
        worldState.dimAckPending = false;
        networkStats.diagLostLogged = false;
        loadProgress.chunksReceived = 0;
        state = State::Connecting;
    }
}
