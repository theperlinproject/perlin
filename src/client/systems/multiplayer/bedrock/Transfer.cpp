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

#include "network/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/LoginClaims.hpp"
#include "network/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/BatchCodec.hpp"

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

    bool GameSession::IsTransferWorker() const { return transferOwner == this; }

    bool GameSession::RequestReconnect() {
        if (IsJava() || lastHost.empty() || transferring || (bedrockSession.net && bedrockSession.net->IsLocalLoopback()))
            return false;
        transferHost = lastHost;
        transferPort = lastPort;
        {
            std::lock_guard<std::mutex> lk(disconnectMutex);
            disconnectInfo = DisconnectInfo{};
        }
        transferRequested = true;
        return true;
    }

    void GameSession::BeginTransfer() {
        transferRequested = false;
        if (Cancelled()) return;
        if (transferThread.joinable())
            transferThread.join();
        transferring = true;
        const std::string host = transferHost;
        const uint16_t port = transferPort;
        try {
            transferThread = std::thread([this, host, port] {
                NameThisThread("perlin-transfer");
                TransferScope scope(this, transferring);
                try {
                    Log("bedrock", "transferring to {}:{}", host, port);
                    if (Cancelled()) return;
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
            transferring.store(false, std::memory_order_release);
            FailConnect("could not start server transfer worker");
        }
    }

    void GameSession::ResetForTransfer() {
        StopBatchPipeline();
        { std::lock_guard<std::mutex> lk(scriptMutex); scriptMessages.Clear(); }
        grantedRadius.store(0);
        viewRadiusChunks = 0;
        bedrockSession.Disconnect();
        ResetWorldForDimension();
        entities.Clear();
        cacheStatusSent = false;
        packsCompletedSent = false;
        lastRequestedChunkRadius = 0;
        SetEmbeddedPaused(false);
        startGameSeen = false;
        spawnSeen = false;
        repeatSpawn = false;
        initializedSent = false;
        gotSpawn = false;
        runtimeId = 0;
        uniqueId = 0;
        ResetPlayerState();
        pose = PlayerPose{};
        haveLastAuthPos = false;
        haveStartPos = false;
        ResetMovementProtocolState();
        dimAckPending = false;
        diagLostLogged = false;
        chunksReceived = 0;
        state = State::Connecting;
    }
}
