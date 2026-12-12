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
    using namespace batchcodec;

    bool GameSession::Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable) {
        if (IsJava() || packetId > wire::PacketHeader::kIdMask)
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
        std::lock_guard<std::mutex> txLock(bedrockSession.txMutex);
        const auto result = bedrockSession.SendLocked(packetId, body, reliable);
        if (result == bedrock::Session::SendResult::CipherError) {
            state = State::Failed;
            return false;
        }
        const bool sent = result == bedrock::Session::SendResult::Sent;
        if (sent) {
            networkStats.txPackets++;
            networkStats.txBytes += body.size();
        }
        networkStats.transmitLatency.Add(
            std::chrono::duration<double, std::milli>(NetworkClock::now() - started).count());
        return sent;
    }

    void GameSession::StartBatchPipeline() {
        if (!observers.replayMode && bedrockSession.StartReceive())
            Log("net", "ordered asynchronous receive codec enabled");
        else
            bedrockSession.batchPipelineAttempted = true;
    }

    void GameSession::StopBatchPipeline() {
        bedrockSession.StopReceive();
        networkStats.transportPingMs = -1.0f;
    }

    bool GameSession::NextBatch(PreparedBatch& out) {
        return bedrockSession.Receive(out);
    }

    void GameSession::HandleBatch(PreparedBatch batch) {
        if (Cancelled())
            return;
        const auto dispatchStarted = NetworkClock::now();
        if (batch.received != NetworkClock::time_point{})
            networkStats.receiveLatency.Add(
                std::chrono::duration<double, std::milli>(dispatchStarted - batch.received).count());
        if (batch.decoding != NetworkClock::time_point{} && batch.ready >= batch.decoding)
            networkStats.codecLatency.Add(
                std::chrono::duration<double, std::milli>(batch.ready - batch.decoding).count());
        struct DispatchTimer {
            LatencySamples& samples;
            NetworkClock::time_point start;
            ~DispatchTimer() {
                samples.Add(std::chrono::duration<double, std::milli>(NetworkClock::now() - start).count());
            }
        } timer{networkStats.dispatchLatency, dispatchStarted};
        if (!batch.error.empty()) {
            lastError = std::move(batch.error);
            state = State::Failed;
            return;
        }
        networkStats.rxWireBytes += batch.wireBytes;
        if (batch.bytes.size() == batch.offset)
            return;
        wire::Reader r(batch.bytes.data() + batch.offset, batch.bytes.size() - batch.offset);
        for (;;) {
            wire::FramedPacket packet;
            const auto result = wire::ReadFramedPacket(r, packet);
            if (result == wire::PacketReadResult::End)
                return;
            if (result != wire::PacketReadResult::Packet) {
                lastError = result == wire::PacketReadResult::TruncatedBatch ? "truncated batch"
                                                                             : "truncated packet header";
                state = State::Failed;
                return;
            }
            if (!packet.header.ForPrimaryClient()) {
                ++networkStats.otherSubClientPackets;
                continue;
            }
            const std::vector<uint8_t> body(packet.body.begin(), packet.body.end());
            if (Cancelled())
                return;
            OnGamePacket(packet.header.id, body);
            if (Cancelled() || state == State::Failed)
                return;
        }
    }
}
