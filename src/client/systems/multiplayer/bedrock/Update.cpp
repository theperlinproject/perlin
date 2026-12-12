#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <chrono>
#include <mutex>
#include <utility>

namespace perlin {
    void bedrock::Session::Update() {
        auto& world = game.worldState;
        auto& loading = game.loadProgress;

        game.bedrockPlayer.ExpirePredictions();
        if (game.state == GameSession::State::InGame) {
            game.PumpInventory();
            game.chunkPipeline.UpdateColumnLod();
            if (world.clientGen)
                game.chunkPipeline.FillUnstreamedColumns();
        }
        if (loading.startGameSeen && !loading.initializedSent)
            FinishLoadingIfReady();
        if (loading.initializedSent && loading.spawnPlacementPending &&
            (!loading.spawnPlacementNeedsPose || loading.spawnPoseConfirmed)) {
            const auto current = game.motionState.Pose();
            if (current.known &&
                session::TerrainFootprintReady(current.x, current.z, 0.5, [&](int cx, int cz) {
                    return game.ColumnSettled(cx, cz) && game.netLevel.ColumnReady(cx, cz);
                })) {
                loading.spawnPlacementPending = false;
                Log("bedrock", "spawn terrain ready at ({},{},{})", current.x, current.y, current.z);
            }
        }
        if (!game.IsReplay() && game.state == GameSession::State::InGame && loading.startGameSeen &&
            loading.lastRequestedChunkRadius.load() !=
                session::RequestedStreamingRadius(loading.chunkRadius, net && net->IsLocalLoopback(),
                                                  loading.initializedSent.load()))
            RequestChunkRadius();
        if (world.dimAckPending) {
            const auto destination = game.motionState.Pose();
            const bool local = net && net->IsLocalLoopback();
            // Perlite resumes interactions after the ack. Wait for the
            // destination columns intersecting the player's collision footprint.
            const bool ready =
                destination.known &&
                session::TerrainFootprintReady(
                    destination.x, destination.z, local ? 0.5 : 16.0, [&](int cx, int cz) {
                        return game.ColumnSettled(cx, cz) && (!local || game.netLevel.HasChunk(cx, cz));
                    });
            if (ready || std::chrono::steady_clock::now() - world.dimAckSince > std::chrono::seconds(4))
                FinishDimensionChange();
        }
        if (!game.observers.replayMode && game.state == GameSession::State::InGame &&
            !game.connectionState.transferring && !game.connectionState.transferRequested &&
            !game.networkStats.diagLostLogged && net && !net->HasLivenessTimeout()) {
            const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();

            const auto lastPacketMs = game.networkStats.ReceiveTotals().lastPacketMs;
            if (lastPacketMs != 0 && nowMs - lastPacketMs > 120000) {
                game.networkStats.diagLostLogged = true;
                std::string why = "The server stopped responding (no data for 2 minutes).";
                {
                    std::lock_guard<std::mutex> lk(game.connectionState.disconnectMutex);
                    if (!game.networkStats.lastViolation.empty())
                        why += "\nThe server had just reported: " + game.networkStats.lastViolation;
                }
                game.SetDisconnectInfo(-1, why, true);
                game.lastError = "connection lost";
                game.state = GameSession::State::Failed;
                Log("net", "CONNECTION LOST (silence watchdog) {}", why);
            }
        }
        if (!net || game.state == GameSession::State::Disconnected ||
            game.state == GameSession::State::Failed)
            return;
        if (game.state == GameSession::State::InGame && !batchPipelineAttempted &&
            !game.connectionState.transferring)
            StartBatchPipeline();
        if (NetworkClock::now() >= game.networkStats.nextTransportSample) {
            const auto stats = net->Stats();
            game.networkStats.transportPingMs.store(static_cast<float>(stats.rttMs),
                                                    std::memory_order_relaxed);
            game.networkStats.nextTransportSample = NetworkClock::now() + std::chrono::seconds(1);
        }
        if (!net->IsConnected()) {
            // The transport can close immediately after queueing a Bedrock
            // DisconnectPacket. Preserve that explicit reason if present.
            PreparedBatch finalBatch;
            while (!game.chunkPipeline.Backpressured() && Receive(finalBatch)) {
                HandleBatch(std::move(finalBatch));
                if (game.state == GameSession::State::Failed)
                    return;
            }
            if (game.chunkPipeline.Backpressured())
                return;
            // The decoder may still be preparing the final DisconnectPacket.
            if (batchPipeline.Active() && !batchPipeline.Drained())
                return;
            if (!game.networkStats.diagLostLogged) {
                game.networkStats.diagLostLogged = true;
                const std::string why = net->LastError().empty() ? "transport closed" : net->LastError();
                Log("net", "CONNECTION LOST (transport closed) state={} lastError='{}' transport='{}'",
                    static_cast<int>(game.state.load()), game.lastError, why);
                // During a normal transfer, the old connection may close. A
                // failed destination connection still must terminate the join.
                if (game.state != GameSession::State::InGame ||
                    (!game.connectionState.transferring && !game.connectionState.transferRequested)) {
                    game.SetDisconnectInfo(-1, why, true);
                    game.lastError = "connection lost: " + why;
                    game.state = GameSession::State::Failed;
                }
            }
            return;
        }
        {
            auto t = std::chrono::steady_clock::now();
            if (game.networkStats.diagAt.time_since_epoch().count() == 0) {
                game.networkStats.diagAt = t;
            } else if (t - game.networkStats.diagAt >= std::chrono::seconds(5)) {
                game.networkStats.diagAt = t;
                const auto received = game.networkStats.ReceiveTotals();
                const uint64_t n = received.packets;
                bool known;
                {
                    std::lock_guard<std::mutex> lk(world.timeMutex);
                    known = world.timeTotal >= 0;
                }
                Log("net", "5s: {} packets (last id {} {}), state={}, time {}, chunks={}",
                    (n - game.networkStats.diagPrevPackets), received.lastId,
                    game.PacketName(received.lastId), static_cast<int>(game.state.load()),
                    (known ? "known" : "UNKNOWN"), loading.chunksReceived.load());
                const auto stats = net->Stats();
                const auto queue = game.networkStats.receiveLatency.Read(),
                           codec = game.networkStats.codecLatency.Read(),
                           dispatch = game.networkStats.dispatchLatency.Read();
                LatencySamples txSnapshot;
                {
                    std::unique_lock lock(txMutex, std::try_to_lock);
                    if (lock.owns_lock())
                        txSnapshot = game.networkStats.transmitLatency;
                }
                const auto tx = txSnapshot.Read();
                Log("net-latency",
                    "rtt={}ms jitter={}ms route={} mtu={} retransmits={} sendQueued={} receiveQueued={} preparedQueued={} async={}",
                    stats.rttMs, stats.jitterMs, stats.route, stats.mtu, stats.retransmits,
                    stats.bufferedSendBytes, stats.bufferedReceiveBytes, batchPipeline.PendingBytes(),
                    batchPipeline.Active() && !batchPipeline.Drained());
                Log("net-latency",
                    "arrival-to-dispatch p50/p95/p99={}/{}/{}ms n={} codec={}/{}/{}ms dispatch={}/{}/{}ms tx={}/{}/{}ms",
                    queue.p50, queue.p95, queue.p99, queue.count, codec.p50, codec.p95, codec.p99,
                    dispatch.p50, dispatch.p95, dispatch.p99, tx.p50, tx.p95, tx.p99);
                game.networkStats.diagPrevPackets = n;
                const uint64_t other = game.networkStats.otherSubClientPackets;
                if (other != game.networkStats.diagPrevOtherSubClientPackets) {
                    Log("net",
                        "sub-client routing: ignored {} packets for unsupported sub-clients ({} total)",
                        other - game.networkStats.diagPrevOtherSubClientPackets, other);
                    game.networkStats.diagPrevOtherSubClientPackets = other;
                }
                const auto counts = game.networkStats.PacketCounts();
                std::string line;
                for (const auto& [pid, c] : counts)
                    line += " " + std::string(game.PacketName(pid)) + "=" + std::to_string(c);
                Log("net", "totals by packet:{}", line);
                Log("net", "latency requests={} replies={} failed={} txPackets={} initialized={}",
                    game.networkStats.latencyRequests.load(), game.networkStats.latencyReplies.load(),
                    game.networkStats.latencyReplyFailures.load(), game.networkStats.txPackets.load(),
                    loading.initializedSent.load());
            }
        }
        PreparedBatch msg;
        const auto receiveStart = std::chrono::steady_clock::now();
        int handled = 0;
        const auto receiveBudget = std::chrono::milliseconds(
            !game.loadProgress.Initialized()
                ? 12
                : (batchPipeline.PendingCount() >= 32 || batchPipeline.PendingBytes() >= 1024 * 1024 ? 8
                                                                                                     : 4));
        while (!game.Cancelled() && !game.chunkPipeline.Backpressured() && Receive(msg)) {
            HandleBatch(std::move(msg));
            if (game.state == GameSession::State::Failed)
                return;
            ++handled;
            if (std::chrono::steady_clock::now() - receiveStart > receiveBudget) {
                if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                    Log("net", "receive budget reached batches={} afterAuthTick={}", handled,
                        game.motionState.LastAuthTick());
                break;
            }
        }
        if (game.state == GameSession::State::ResourcePacks) {
            const auto again = packs.Tick();
            if (again.step == PackDownloader::Step::Failed) {
                game.lastError = "resource pack download failed: " + again.message;
                game.state = GameSession::State::Failed;
            } else if (again.step == PackDownloader::Step::RequestChunk) {
                for (const uint32_t index : again.chunks)
                    if (!game.Send(proto::ResourcePackChunkRequestPacket{.packId = again.packId,
                                                                         .chunkIndex = index}))
                        Log("packs", "could not send retry for chunk {} of {}", index, again.packId);
            }
        }
    }
}
