#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace perlin {
    void bedrock::Session::FinishLoadingIfReady() {
        const auto now = std::chrono::steady_clock::now();
        const auto current = game.motionState.Pose();
        const bool initialRemoteSpawn = game.loadProgress.spawnSeen && !game.loadProgress.repeatSpawn &&
                                        !game.worldState.dimAckPending && net && !net->IsLocalLoopback() &&
                                        now - game.loadProgress.spawnAt >= std::chrono::seconds(1);
        const auto ready = session::SelectSpawnTerrain(
            current.x, current.z, current.known, initialRemoteSpawn && !game.loadProgress.spawnPoseConfirmed,
            game.loadProgress.viewCenterChunk[0], game.loadProgress.viewCenterChunk[1],
            game.loadProgress.viewRadiusChunks, [&](int cx, int cz) {
                return game.ColumnSettled(cx, cz) && game.netLevel.ColumnReady(cx, cz);
            });
        const bool waitingForTerrain = ready == session::SpawnTerrain::Wait;
        // Some proxies send PlayerSpawn and wait for its ACK before sending any terrain.
        if (waitingForTerrain && !session::CanAcknowledgeSpawnBeforeTerrain(
                                     initialRemoteSpawn, current.known, game.loadProgress.ChunksReceived(),
                                     game.loadProgress.viewRadiusChunks))
            return;
        // Some older proxies omit PlayerSpawn; tolerate that only after terrain actually exists.
        if (!game.loadProgress.spawnSeen && now - game.loadProgress.startGameAt <= std::chrono::seconds(8))
            return;
        // The initial StartGame starts a loading screen. A subsequent
        // PlayerSpawn on the same connection does not necessarily do so.
        if (!game.loadProgress.repeatSpawn)
            SendLoadingScreen(false);
        const bool publisher = ready == session::SpawnTerrain::Publisher;
        // The ACK carries only the runtime ID. A publisher fallback also needs
        // authoritative placement before the collision footprint can be checked.
        game.loadProgress.spawnPlacementNeedsPose = publisher;
        game.loadProgress.spawnPlacementPending = publisher || waitingForTerrain;
        if (AcknowledgeSpawn()) {
            game.loadProgress.repeatSpawn = false;
            if (publisher)
                Log("bedrock",
                    "initialization ACK at streamed publisher column ({},{}); waiting for authoritative player placement",
                    game.loadProgress.viewCenterChunk[0].load(), game.loadProgress.viewCenterChunk[1].load());
            else if (waitingForTerrain)
                Log("bedrock", "initialization ACK sent before terrain; waiting for spawn columns");
        } else {
            game.loadProgress.spawnPlacementPending = false;
        }
    }

    bool bedrock::Session::RequestChunkRadius() {
        auto& loading = game.loadProgress;

        proto::RequestChunkRadiusPacket p;
        const int requested = loading.chunkRadius;
        p.chunkRadius = session::RequestedStreamingRadius(requested, net && net->IsLocalLoopback(),
                                                          loading.initializedSent.load());
        p.maxRadius = std::max(requested, loading.maxViewDistance);
        Log("bedrock", "RequestChunkRadius {}", p.chunkRadius);
        if (!game.Send(p))
            return false;
        loading.lastRequestedChunkRadius = p.chunkRadius;
        return true;
    }

    bool bedrock::Session::AcknowledgeSpawn() {
        if (game.motionState.runtimeId == 0)
            return false;
        proto::SetLocalPlayerAsInitializedPacket p;
        p.runtimeEntityId = game.motionState.runtimeId;
        Log("bedrock", "SetLocalPlayerAsInitialized");
        if (!game.Send(p))
            return false;
        game.loadProgress.initializedSent = true;
        return true;
    }

    bool bedrock::Session::SendLoadingScreen(bool start, std::optional<uint32_t> id) {
        proto::ServerboundLoadingScreenPacket p;
        p.type = start ? 1 : 2;
        p.loadingScreenId = id;
        return game.Send(p);
    }

    void bedrock::Session::FinishDimensionChange() {
        auto& world = game.worldState;

        if (!world.dimAckPending.exchange(false))
            return;
        Log("bedrock", "dimension {} loaded, acknowledging", world.dimensionId.load());
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG")) {
            const auto current = game.motionState.Pose();
            const bool settled = game.ColumnSettled(static_cast<int>(std::floor(current.x)) >> 4,
                                                    static_cast<int>(std::floor(current.z)) >> 4);
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - world.dimAckSince)
                                     .count();
            Log("bedrock", "dimension_ack afterAuthTick={} elapsedMs={} columnSettled={} pos=({},{},{})",
                game.motionState.LastAuthTick(), elapsed, settled, current.x, current.y, current.z);
        }
        game.bedrockPlayer.SendPlayerAction(static_cast<uint32_t>(proto::Action::DimensionChangeAck), 0, 0, 0,
                                            0);
        SendLoadingScreen(false, world.dimLoadingId);
    }
}
