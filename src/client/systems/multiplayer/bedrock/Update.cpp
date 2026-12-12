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
    void GameSession::UpdateBedrock() {
        ExpirePredictions();
        if (state == State::InGame) {
            InvPump();
            UpdateColumnLod();
            if (clientGen)
                FillUnstreamedColumns();
        }
        if (startGameSeen && !initializedSent)
            FinishLoadingIfReady();
        if (initializedSent && spawnPlacementPending && (!spawnPlacementNeedsPose || spawnPoseConfirmed)) {
            const auto current = GetPose();
            if (current.known && session::TerrainFootprintReady(current.x, current.z, 0.5,
                    [&](int cx, int cz) { return ColumnSettled(cx, cz) && netLevel.ColumnReady(cx, cz); })) {
                spawnPlacementPending = false;
                Log("bedrock", "spawn terrain ready at ({},{},{})", current.x, current.y, current.z);
            }
        }
        if (!IsReplay() && state == State::InGame && startGameSeen &&
            lastRequestedChunkRadius.load() != session::RequestedStreamingRadius(
                chunkRadius, bedrockSession.net && bedrockSession.net->IsLocalLoopback(), initializedSent.load()))
            SendRequestChunkRadius();
        if (dimAckPending) {
            const auto destination = GetPose();
            const bool local = bedrockSession.net && bedrockSession.net->IsLocalLoopback();
            // Perlite resumes interactions after the ack. Wait for the
            // destination columns intersecting the player's collision footprint.
            const bool ready = destination.known &&
                session::TerrainFootprintReady(destination.x, destination.z, local ? 0.5 : 16.0,
                    [&](int cx, int cz) {
                        return ColumnSettled(cx, cz) && (!local || netLevel.HasChunk(cx, cz));
                    });
            if (ready || std::chrono::steady_clock::now() - dimAckSince > std::chrono::seconds(4))
                FinishDimensionChange();
        }
        if (!replayMode && state == State::InGame && !transferring && !transferRequested && !diagLostLogged &&
            lastPacketMs.load() != 0 && bedrockSession.net && !bedrockSession.net->HasLivenessTimeout()) {
            const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();

            if (nowMs - lastPacketMs.load() > 120000) {
                diagLostLogged = true;
                std::string why = "The server stopped responding (no data for 2 minutes).";
                {
                    std::lock_guard<std::mutex> lk(disconnectMutex);
                    if (!lastViolation.empty())
                        why += "\nThe server had just reported: " + lastViolation;
                }
                SetDisconnectInfo(-1, why, true);
                lastError = "connection lost";
                state = State::Failed;
                Log("net", "CONNECTION LOST (silence watchdog) {}", why);
            }
        }
        if (!bedrockSession.net || state == State::Disconnected || state == State::Failed)
            return;
        if (state == State::InGame && !bedrockSession.batchPipelineAttempted && !transferring)
            StartBatchPipeline();
        if (NetworkClock::now() >= nextTransportSample) {
            const auto stats = bedrockSession.net->Stats();
            transportPingMs.store(static_cast<float>(stats.rttMs), std::memory_order_relaxed);
            nextTransportSample = NetworkClock::now() + std::chrono::seconds(1);
        }
        if (!bedrockSession.net->IsConnected()) {
            // The transport can close immediately after queueing a Bedrock
            // DisconnectPacket. Preserve that explicit reason if present.
            PreparedBatch finalBatch;
            while (!ChunkReceiveBackpressured() && NextBatch(finalBatch)) {
                HandleBatch(std::move(finalBatch));
                if (state == State::Failed)
                    return;
            }
            if (ChunkReceiveBackpressured()) return;
            // The decoder may still be preparing the final DisconnectPacket.
            if (bedrockSession.batchPipeline.Active() && !bedrockSession.batchPipeline.Drained()) return;
            if (!diagLostLogged) {
                diagLostLogged = true;
                const std::string why = bedrockSession.net->LastError().empty() ? "transport closed" : bedrockSession.net->LastError();
                Log("net", "CONNECTION LOST (transport closed) state={} lastError='{}' transport='{}'",
                    static_cast<int>(state.load()), lastError, why);
                // During a normal transfer, the old connection may close. A
                // failed destination connection still must terminate the join.
                if (state != State::InGame || (!transferring && !transferRequested)) {
                    SetDisconnectInfo(-1, why, true);
                    lastError = "connection lost: " + why;
                    state = State::Failed;
                }
            }
            return;
        }
        {
            auto t = std::chrono::steady_clock::now();
            if (diagAt.time_since_epoch().count() == 0) {
                diagAt = t;
            } else if (t - diagAt >= std::chrono::seconds(5)) {
                diagAt = t;
                uint64_t n = diagPackets;
                bool known;
                {
                    std::lock_guard<std::mutex> lk(timeMutex);
                    known = timeTotal >= 0;
                }
                Log("net", "5s: {} packets (last id {} {}), state={}, time {}, chunks={}",
                    (n - diagPrevPackets), diagLastId.load(), PacketName(diagLastId),
                    static_cast<int>(state.load()), (known ? "known" : "UNKNOWN"), chunksReceived.load());
                const auto stats = bedrockSession.net->Stats();
                const auto queue = receiveLatency.Read(), codec = codecLatency.Read(), dispatch = dispatchLatency.Read();
                LatencySamples txSnapshot;
                { std::unique_lock lock(bedrockSession.txMutex, std::try_to_lock);
                  if (lock.owns_lock()) txSnapshot = transmitLatency; }
                const auto tx = txSnapshot.Read();
                Log("net-latency", "rtt={}ms jitter={}ms route={} mtu={} retransmits={} sendQueued={} receiveQueued={} preparedQueued={} async={}",
                    stats.rttMs, stats.jitterMs, stats.route, stats.mtu, stats.retransmits,
                    stats.bufferedSendBytes, stats.bufferedReceiveBytes, bedrockSession.batchPipeline.PendingBytes(), bedrockSession.batchPipeline.Active() && !bedrockSession.batchPipeline.Drained());
                Log("net-latency", "arrival-to-dispatch p50/p95/p99={}/{}/{}ms n={} codec={}/{}/{}ms dispatch={}/{}/{}ms tx={}/{}/{}ms",
                    queue.p50, queue.p95, queue.p99, queue.count, codec.p50, codec.p95, codec.p99,
                    dispatch.p50, dispatch.p95, dispatch.p99, tx.p50, tx.p95, tx.p99);
                diagPrevPackets = n;
                const uint64_t other = otherSubClientPackets.load(std::memory_order_relaxed);
                if (other != diagPrevOtherSubClientPackets) {
                    Log("net", "sub-client routing: ignored {} packets for unsupported sub-clients ({} total)",
                        other - diagPrevOtherSubClientPackets, other);
                    diagPrevOtherSubClientPackets = other;
                }
                std::map<uint32_t, uint64_t> counts;
                {
                    std::lock_guard<std::mutex> lk(idCountMutex);
                    counts = idCounts;
                }
                std::string line;
                for (const auto& [pid, c] : counts)
                    line += " " + std::string(PacketName(pid)) + "=" + std::to_string(c);
                Log("net", "totals by packet:{}", line);
                Log("net", "latency requests={} replies={} failed={} txPackets={} initialized={}",
                    latencyRequests.load(), latencyReplies.load(), latencyReplyFailures.load(),
                    txPackets.load(), initializedSent.load());
            }
        }
        PreparedBatch msg;
        const auto receiveStart = std::chrono::steady_clock::now();
        int handled = 0;
        const auto receiveBudget = std::chrono::milliseconds(
            !Initialized() ? 12 : (bedrockSession.batchPipeline.PendingCount() >= 32 || bedrockSession.batchPipeline.PendingBytes() >= 1024 * 1024 ? 8 : 4));
        while (!Cancelled() && !ChunkReceiveBackpressured() && NextBatch(msg)) {
            HandleBatch(std::move(msg));
            if (state == State::Failed)
                return;
            ++handled;
            if (std::chrono::steady_clock::now() - receiveStart > receiveBudget) {
                if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                    Log("net", "receive budget reached batches={} afterAuthTick={}", handled, LastAuthTick());
                break;
            }
        }
        if (state == State::ResourcePacks) {
            const auto again = packs.Tick();
            if (again.step == PackDownloader::Step::Failed) {
                lastError = "resource pack download failed: " + again.message;
                state = State::Failed;
            } else if (again.step == PackDownloader::Step::RequestChunk) {
                for (const uint32_t index : again.chunks)
                    if (!Send(proto::ResourcePackChunkRequestPacket{.packId = again.packId, .chunkIndex = index}))
                        Log("packs", "could not send retry for chunk {} of {}", index, again.packId);
            }
        }
    }
}
