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
    bool
    GameSession::SendResourcePackResponse(proto::ResourcePackClientResponsePacketResponseStatus status) {
        using Status = proto::ResourcePackClientResponsePacketResponseStatus;
        const char* name = "resourcepackstackfinished";
        switch (status) {
        case Status::Refused:
            name = "cancel";
            break;
        case Status::SendPacks:
            name = "downloading";
            break;
        case Status::HaveAllPacks:
            name = "downloadingfinished";
            break;
        default:
            break;
        }
        Log("bedrock", "ResourcePackClientResponse {}", static_cast<int>(status));
        proto::ResourcePackClientResponsePacket p;
        p.responseStatus = status;
        p.responseStatusName = name;
        return Send(p);
    }

    void GameSession::FinishLoadingIfReady() {
        const auto now = std::chrono::steady_clock::now();
        const auto current = GetPose();
        const bool initialRemoteSpawn = spawnSeen && !repeatSpawn && !dimAckPending &&
            bedrockSession.net && !bedrockSession.net->IsLocalLoopback() && now - spawnAt >= std::chrono::seconds(1);
        const auto ready = session::SelectSpawnTerrain(
            current.x, current.z, current.known, initialRemoteSpawn && !spawnPoseConfirmed, viewCenterChunk[0],
            viewCenterChunk[1], viewRadiusChunks,
            [&](int cx, int cz) { return ColumnSettled(cx, cz) && netLevel.ColumnReady(cx, cz); });
        const bool waitingForTerrain = ready == session::SpawnTerrain::Wait;
        // Some proxies send PlayerSpawn and wait for its ACK before sending any terrain.
        if (waitingForTerrain && !session::CanAcknowledgeSpawnBeforeTerrain(
                                     initialRemoteSpawn, current.known, ChunksReceived(), viewRadiusChunks))
            return;
        // Some older proxies omit PlayerSpawn; tolerate that only after terrain actually exists.
        if (!spawnSeen && now - startGameAt <= std::chrono::seconds(8)) return;
        // The initial StartGame starts a loading screen. A subsequent
        // PlayerSpawn on the same connection does not necessarily do so.
        if (!repeatSpawn) SendLoadingScreen(false);
        const bool publisher = ready == session::SpawnTerrain::Publisher;
        // The ACK carries only the runtime ID. A publisher fallback also needs
        // authoritative placement before the collision footprint can be checked.
        spawnPlacementNeedsPose = publisher;
        spawnPlacementPending = publisher || waitingForTerrain;
        if (SendSetLocalPlayerAsInitialized()) {
            repeatSpawn = false;
            if (publisher)
                Log("bedrock", "initialization ACK at streamed publisher column ({},{}); waiting for authoritative player placement",
                    viewCenterChunk[0].load(), viewCenterChunk[1].load());
            else if (waitingForTerrain)
                Log("bedrock", "initialization ACK sent before terrain; waiting for spawn columns");
        } else {
            spawnPlacementPending = false;
        }
    }

    bool GameSession::SendClientCacheStatus() {
        return Send(proto::ClientCacheStatusPacket{.enabled = BlobCache::Instance().Usable()});
    }

    bool GameSession::SendRequestChunkRadius() {
        if (IsJava()) {
            // JavaTickStart sends C15 when the clamped view distance changes.
            grantedRadius = chunkRadius;
            return true;
        }
        proto::RequestChunkRadiusPacket p;
        const int requested = chunkRadius;
        p.chunkRadius = session::RequestedStreamingRadius(requested, bedrockSession.net && bedrockSession.net->IsLocalLoopback(),
                                                          initializedSent.load());
        p.maxRadius = std::max(requested, maxViewDistance);
        Log("bedrock", "RequestChunkRadius {}", p.chunkRadius);
        if (!Send(p))
            return false;
        lastRequestedChunkRadius = p.chunkRadius;
        return true;
    }

    bool GameSession::SendSetLocalPlayerAsInitialized() {
        if (runtimeId == 0)
            return false;
        proto::SetLocalPlayerAsInitializedPacket p;
        p.runtimeEntityId = runtimeId;
        Log("bedrock", "SetLocalPlayerAsInitialized");
        if (!Send(p))
            return false;
        initializedSent = true;
        return true;
    }

    bool GameSession::SendLoadingScreen(bool start, std::optional<uint32_t> id) {
        proto::ServerboundLoadingScreenPacket p;
        p.type = start ? 1 : 2;
        p.loadingScreenId = id;
        return Send(p);
    }

    void GameSession::FinishDimensionChange() {
        if (!dimAckPending.exchange(false))
            return;
        Log("bedrock", "dimension {} loaded, acknowledging", dimensionId.load());
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG")) {
            const auto current = GetPose();
            const bool settled = ColumnSettled(static_cast<int>(std::floor(current.x)) >> 4,
                                               static_cast<int>(std::floor(current.z)) >> 4);
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - dimAckSince)
                                     .count();
            Log("bedrock", "dimension_ack afterAuthTick={} elapsedMs={} columnSettled={} pos=({},{},{})",
                LastAuthTick(), elapsed, settled, current.x, current.y, current.z);
        }
        SendPlayerAction(static_cast<uint32_t>(proto::Action::DimensionChangeAck), 0, 0, 0, 0);
        SendLoadingScreen(false, dimLoadingId);
    }
}
