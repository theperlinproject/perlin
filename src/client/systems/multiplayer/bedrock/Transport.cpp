#include "client/systems/multiplayer/GameSession.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <set>
#include <chrono>
#include <mutex>
#include <utility>

namespace perlin {

    bool bedrock::Session::Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable) {
        auto& observers = game.observers;
        auto& stats = game.networkStats;

        if (game.IsJava() || packetId > wire::PacketHeader::kIdMask)
            return false;
        // Every caller binds the settings for these bytes. Keep that snapshot
        // through taps and logging even if a reconnect changes the session.
        if (observers.sentTapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(observers.tapMutex);
            if (observers.sentTap)
                observers.sentTap(packetId, body);
        }
        if (observers.replayMode)
            return true;
        packetlog::Record(true, packetId, body.data(), body.size());
        if ((packetId == 144 || packetId == 36 || packetId == 44 || packetId == 31) &&
            observers.tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(observers.tapMutex);
            if (observers.recordTap)
                observers.recordTap(1, packetId, body);
        }
        if (observers.dropOutActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(observers.dropMutex);
            if (std::ranges::find(observers.droppedOut, packetId) != observers.droppedOut.end())
                return true;
        }
        const auto started = NetworkClock::now();
        std::lock_guard<std::mutex> txLock(txMutex);
        const auto result = SendLocked(packetId, body, reliable);
        if (result == bedrock::Session::SendResult::CipherError) {
            game.state = GameSession::State::Failed;
            return false;
        }
        const bool sent = result == bedrock::Session::SendResult::Sent;
        if (sent) {
            stats.txPackets++;
            stats.txBytes += body.size();
        }
        stats.transmitLatency.Add(
            std::chrono::duration<double, std::milli>(NetworkClock::now() - started).count());
        return sent;
    }

    void bedrock::Session::StartBatchPipeline() {
        if (!game.observers.replayMode && StartReceive())
            Log("net", "ordered asynchronous receive codec enabled");
        else
            batchPipelineAttempted = true;
    }

    void bedrock::Session::StopBatchPipeline() {
        StopReceive();
        game.networkStats.transportPingMs = -1.0f;
    }

    void bedrock::Session::HandleBatch(PreparedBatch batch) {
        auto& stats = game.networkStats;

        if (game.Cancelled())
            return;
        const auto dispatchStarted = NetworkClock::now();
        if (batch.received != NetworkClock::time_point{})
            stats.receiveLatency.Add(
                std::chrono::duration<double, std::milli>(dispatchStarted - batch.received).count());
        if (batch.decoding != NetworkClock::time_point{} && batch.ready >= batch.decoding)
            stats.codecLatency.Add(
                std::chrono::duration<double, std::milli>(batch.ready - batch.decoding).count());
        struct DispatchTimer {
            LatencySamples& samples;
            NetworkClock::time_point start;
            ~DispatchTimer() {
                samples.Add(std::chrono::duration<double, std::milli>(NetworkClock::now() - start).count());
            }
        } timer{stats.dispatchLatency, dispatchStarted};
        if (!batch.error.empty()) {
            game.lastError = std::move(batch.error);
            game.state = GameSession::State::Failed;
            return;
        }
        stats.rxWireBytes += batch.wireBytes;
        if (batch.bytes.size() == batch.offset)
            return;
        wire::Reader r(batch.bytes.data() + batch.offset, batch.bytes.size() - batch.offset);
        for (;;) {
            wire::FramedPacket packet;
            const auto result = wire::ReadFramedPacket(r, packet);
            if (result == wire::PacketReadResult::End)
                return;
            if (result != wire::PacketReadResult::Packet) {
                game.lastError = result == wire::PacketReadResult::TruncatedBatch ? "truncated batch"
                                                                                  : "truncated packet header";
                game.state = GameSession::State::Failed;
                return;
            }
            if (!packet.header.ForPrimaryClient()) {
                ++stats.otherSubClientPackets;
                continue;
            }
            const std::vector<uint8_t> body(packet.body.begin(), packet.body.end());
            if (game.Cancelled())
                return;
            DispatchPacket(packet.header.id, body);
            if (game.Cancelled() || game.state == GameSession::State::Failed)
                return;
        }
    }

    void bedrock::Session::DispatchPacket(uint32_t id, const std::vector<uint8_t>& body, bool injected) {
        if (game.Cancelled())
            return;
        const net::context::Settings codec = game.PacketCodecSettings();
        const net::context::ScopedSettings codecScope(codec);
        game.networkStats.ReceivedBedrockPacket(id, body.size());
        if (game.observers.onPacket)
            game.observers.onPacket(id, body);
        if (game.observers.tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(game.observers.tapMutex);
            if (game.observers.recordTap)
                game.observers.recordTap(injected ? 2 : 0, id, body);
        }
        if (game.observers.dropActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(game.observers.dropMutex);
            if (std::ranges::find(game.observers.dropped, id) != game.observers.dropped.end())
                return;
        }
        {
            static std::atomic<unsigned> dumped{0};
            const unsigned number = dumped.load(std::memory_order_relaxed);
            if (number < 12 && dumped.fetch_add(1, std::memory_order_relaxed) < 12) {
                static const char* hx = "0123456789abcdef";
                std::string h;
                for (size_t i = 0; i < body.size() && i < 64; i++) {
                    h += hx[body[i] >> 4];
                    h += hx[body[i] & 15];
                }
                Log("net", "packet #{} id {} len {} hex {}", number + 1, id, body.size(), h);
            }
        }
        {
            static std::set<uint32_t> seen;
            static std::mutex seenMutex;
            std::lock_guard lock(seenMutex);
            if (seen.insert(id).second)
                Log("net", "first {} (id {}, {} bytes)", proto::PacketName(id), id, body.size());
        }

        packetlog::Record(false, id, body.data(), body.size());
        if (id == proto::LevelChunkPacket::kId || id == proto::SubchunkPacket::kId ||
            id == proto::ClientCacheMissResponsePacket::kId || id == proto::UpdateBlockPacket::kId ||
            id == proto::UpdateBlockSyncedPacket::kId || id == proto::UpdateSubchunkBlocksPacket::kId ||
            id == proto::BlockEntityDataPacket::kId) {
            game.chunkPipeline.Enqueue(game.netLevel, id, body, codec);
            return;
        }
        bool worldRead = id == proto::ContainerOpenPacket::kId || id == proto::OpenSignPacket::kId;
        if (id == proto::LevelEventPacket::kId) {
            proto::LevelEventPacket event;
            net::ReadStream stream(body.data(), body.size());
            if (proto::Read(stream, event))
                worldRead = event.event == proto::LevelEventPacketEvent::BlockStartBreak ||
                            event.event == proto::LevelEventPacketEvent::BlockBreakSpeed ||
                            event.event == proto::LevelEventPacketEvent::BlockStopBreak;
        }
        if (worldRead) {
            const uint64_t generation = game.chunkPipeline.ReceivedGeneration(game.netLevel);
            const auto barrier = game.chunkPipeline.WaitForEarlierWork(game.netLevel, generation);
            if (barrier == bedrock::ChunkPipeline::BarrierResult::Cancelled)
                return;
            if (barrier == bedrock::ChunkPipeline::BarrierResult::Reentrant) {
                Log("chunk", "cancelled reentrant world-reading packet {} from the chunk worker",
                    proto::PacketName(id));
                return;
            }
            std::lock_guard commitLock(game.chunkPipeline.commitMutex);
            if (generation != game.netLevel.IngestGeneration())
                return;
            game.dispatcher.Dispatch(id, body.data(), body.size());
            return;
        }
        game.dispatcher.Dispatch(id, body.data(), body.size());
    }

    bool bedrock::Session::SendLatencyReply(uint64_t timestamp) {
        proto::NetworkStackLatencyPacket p;
        // The native reader converts milliseconds to nanoseconds in an unsigned
        // 64-bit value. The reply writes that value and keeps the server flag.
        p.timestamp = timestamp * uint64_t{1'000'000};
        p.needsResponse = 1;
        ++game.networkStats.latencyRequests;
        if (game.Send(p)) {
            ++game.networkStats.latencyReplies;
            return true;
        }
        ++game.networkStats.latencyReplyFailures;
        return false;
    }
}
