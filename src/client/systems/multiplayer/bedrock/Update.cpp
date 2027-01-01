#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <chrono>
#include <utility>

namespace perlin {
    void bedrock::Session::Update() {
        auto& world = game.World();
        auto& loading = game.Loading();

        if (game.Connection().Failed() || game.Connection().stage == session::ConnectionStage::Disconnected)
            return;
        if (game.Connection().InGame() && game.chunkPipeline.cacheStalled.exchange(false)) {
            if (net && !net->IsLocalLoopback() && !game.Observers().replayMode) {
                disableCacheForRetry = true;
                Log("bedrock", "terrain blob delivery stalled; reconnecting with client cache disabled");
                game.Connection().report.SetDisconnect(
                    -1, "Terrain cache delivery stalled; retrying without the blob cache.", true);
                game.Connection().Fail("terrain cache delivery stalled");
                return;
            }
        }
        game.bedrockPlayer.ExpirePredictions();
        if (game.Connection().InGame()) {
            game.PumpInventory();
            game.chunkPipeline.UpdateColumnLod();
            if (world.clientGen)
                game.chunkPipeline.FillUnstreamedColumns();
        }
        if (loading.startGameSeen && !loading.initializedSent)
            FinishLoadingIfReady();
        if (loading.initializedSent && loading.spawnPlacementPending &&
            (!loading.spawnPlacementNeedsPose || loading.spawnPoseConfirmed)) {
            const auto current = game.Movement().Pose();
            if (current.known &&
                session::TerrainFootprintReady(current.x, current.z, 0.5, [&](int cx, int cz) {
                    return game.ColumnSettled(cx, cz) && game.NetLevel().ColumnReady(cx, cz);
                })) {
                TraceJoin("spawn columns ready");
                loading.spawnPlacementPending = false;
                Log("bedrock", "spawn terrain ready at ({},{},{})", current.x, current.y, current.z);
            }
        }
        // Detect a stalled initial spawn independently of chat/entity traffic.
        // A slowly progressing world is not treated as a timeout.
        if (loading.startGameSeen && !loading.Initialized() && !loading.repeatSpawn && !world.dimAckPending &&
            net && !net->IsLocalLoopback() && !game.Observers().replayMode) {
            const auto now = std::chrono::steady_clock::now();
            const int columns = loading.chunksReceived.load();
            const uint64_t sections = game.chunkPipeline.subChunksApplied.load();
            const bool ack = loading.initializedSent;
            if (terrainProgressAt == std::chrono::steady_clock::time_point{} ||
                columns != terrainProgressColumns || sections != terrainProgressSections ||
                ack != terrainProgressAck) {
                terrainProgressAt = now;
                terrainProgressColumns = columns;
                terrainProgressSections = sections;
                terrainProgressAck = ack;
            } else if (now - terrainProgressAt >= std::chrono::seconds(45)) {
                Log("bedrock",
                    "initial spawn terrain stopped progressing (columns={}, sections={}, spawn={}, "
                    "initialized={})",
                    columns, sections, loading.spawnSeen, ack);
                disableCacheForRetry = true;
                game.Connection().Lose("initial spawn terrain stopped progressing");
                return;
            }
        } else {
            terrainProgressAt = {};
        }
        if (!game.Observers().replayMode && game.Connection().InGame() && loading.startGameSeen &&
            loading.lastRequestedChunkRadius != PlannedChunkRadius())
            RequestChunkRadius();
        AcknowledgeDimensionIfReady();
        if (!game.Observers().replayMode && game.Connection().InGame() && !game.Connection().transferring &&
            !game.Connection().transferRequested && !game.Stats().diagLostLogged && net &&
            !net->HasLivenessTimeout()) {
            const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();

            const auto lastPacketMs = game.Stats().ReceiveTotals().lastPacketMs;
            if (lastPacketMs != 0 && nowMs - lastPacketMs > 120000) {
                game.Stats().diagLostLogged = true;
                std::string why = "The server stopped responding (no data for 2 minutes).";
                if (!game.Stats().lastViolation.empty())
                    why += "\nThe server had just reported: " + game.Stats().lastViolation;
                game.Connection().report.SetDisconnect(-1, why, true);
                game.Connection().Fail("connection lost");
                Log("net", "CONNECTION LOST (silence watchdog) {}", why);
            }
        }
        if (!net || game.Connection().stage == session::ConnectionStage::Disconnected ||
            game.Connection().Failed())
            return;
        if (game.Connection().InGame() && !batchPipelineAttempted && !game.Connection().transferring)
            StartBatchPipeline();
        if (NetworkClock::now() >= game.Stats().nextTransportSample) {
            const auto stats = net->Stats();
            game.Stats().transportPingMs.store(static_cast<float>(stats.rttMs), std::memory_order_relaxed);
            game.Stats().nextTransportSample = NetworkClock::now() + std::chrono::seconds(1);
        }
        if (!net->IsConnected()) {
            // The transport can close immediately after queueing a Bedrock
            // DisconnectPacket. Preserve that explicit reason if present.
            while (!game.chunkPipeline.Backpressured() && HandleNext()) {
                if (game.Connection().Failed())
                    return;
            }
            if (game.chunkPipeline.Backpressured())
                return;
            // The decoder may still be preparing the final DisconnectPacket.
            if (batchPipeline.Active() && !batchPipeline.Drained())
                return;
            if (!game.Stats().diagLostLogged) {
                game.Stats().diagLostLogged = true;
                const std::string why = net->LastError().empty() ? "transport closed" : net->LastError();
                Log("net", "CONNECTION LOST (transport closed) state={} lastError='{}' transport='{}'",
                    static_cast<int>(game.Connection().stage.load()), game.Connection().report.Error(), why);
                // During a normal transfer, the old connection may close. A
                // failed destination connection still must terminate the join.
                if (!game.Connection().InGame() ||
                    (!game.Connection().transferring && !game.Connection().transferRequested)) {
                    game.Connection().report.SetDisconnect(-1, why, true);
                    game.Connection().Fail("connection lost: " + why);
                }
            }
            return;
        }
        {
            auto t = std::chrono::steady_clock::now();
            if (game.Stats().diagAt.time_since_epoch().count() == 0) {
                game.Stats().diagAt = t;
            } else if (t - game.Stats().diagAt >= std::chrono::seconds(5)) {
                game.Stats().diagAt = t;
                const auto received = game.Stats().ReceiveTotals();
                const uint64_t n = received.packets;
                Log("net", "5s: {} packets (last id {} {}), state={}, time {}, chunks={}",
                    (n - game.Stats().diagPrevPackets), received.lastId, proto::PacketName(received.lastId),
                    static_cast<int>(game.Connection().stage.load()),
                    (world.timeTotal >= 0 ? "known" : "UNKNOWN"), loading.chunksReceived.load());
                const auto stats = net->Stats();
                const auto queue = game.Stats().receiveLatency.Read(),
                           codec = game.Stats().codecLatency.Read(),
                           dispatch = game.Stats().dispatchLatency.Read();
                LatencySamples txSnapshot;
                {
                    std::unique_lock lock(txMutex, std::try_to_lock);
                    if (lock.owns_lock())
                        txSnapshot = game.Stats().transmitLatency;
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
                game.Stats().diagPrevPackets = n;
                const uint64_t other = game.Stats().otherSubClientPackets;
                if (other != game.Stats().diagPrevOtherSubClientPackets) {
                    Log("net",
                        "sub-client routing: ignored {} packets for unsupported sub-clients ({} total)",
                        other - game.Stats().diagPrevOtherSubClientPackets, other);
                    game.Stats().diagPrevOtherSubClientPackets = other;
                }
                const auto counts = game.Stats().PacketCounts();
                std::string line;
                for (const auto& [pid, c] : counts)
                    line += " " + std::string(proto::PacketName(pid)) + "=" + std::to_string(c);
                Log("net", "totals by packet:{}", line);
                Log("net", "latency requests={} replies={} failed={} txPackets={} initialized={}",
                    game.Stats().latencyRequests, game.Stats().latencyReplies,
                    game.Stats().latencyReplyFailures, game.Stats().txPackets.load(),
                    loading.initializedSent);
            }
        }
        const auto receiveStart = std::chrono::steady_clock::now();
        int handled = 0;
        const auto receiveBudget = std::chrono::milliseconds(
            !game.Loading().Initialized()
                ? 12
                : (batchPipeline.PendingCount() >= 32 || batchPipeline.PendingBytes() >= 1024 * 1024 ? 8
                                                                                                     : 4));
        while (!game.Connection().Cancelled() && !game.chunkPipeline.Backpressured() && HandleNext()) {
            if (game.Connection().Failed())
                return;
            ++handled;
            if (std::chrono::steady_clock::now() - receiveStart > receiveBudget) {
                if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                    Log("net", "receive budget reached batches={} afterAuthTick={}", handled,
                        game.Movement().LastAuthTick());
                break;
            }
        }
        const auto backlog = game.chunkPipeline.SettleBlocksBesidePlayer();
        net->SetChunkBacklog(backlog);
        // The packets just read may complete the arrival. The server waits for this answer.
        AcknowledgeDimensionIfReady();
        if (game.Connection().stage == session::ConnectionStage::ResourcePacks) {
            PollWebPacks();
            const auto again = packs.Tick();
            if (again.step == PackDownloader::Step::Failed) {
                game.Connection().Lose("resource pack download failed: " + again.message);
            } else if (again.step == PackDownloader::Step::RequestChunk) {
                for (const uint32_t index : again.chunks)
                    if (!game.Send(proto::ResourcePackChunkRequestPacket{.packId = again.packId,
                                                                         .chunkIndex = index}))
                        Log("packs", "could not send retry for chunk {} of {}", index, again.packId);
            }
        }
    }
}
