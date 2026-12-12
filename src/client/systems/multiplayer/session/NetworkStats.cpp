#include "client/systems/multiplayer/session/NetworkStats.hpp"

namespace perlin::session {

    void NetworkStats::ReceivedBedrockPacket(uint32_t id, size_t size) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        std::lock_guard lock(receiveMutex);
        ++received.packets;
        received.bytes += size;
        received.lastId = id;
        received.lastPacketMs = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        ++idCounts[id];
    }

    void NetworkStats::SetJavaTotals(uint64_t bytes, uint64_t packets) {
        std::lock_guard lock(receiveMutex);
        received.bytes = bytes;
        received.packets = packets;
    }

    NetworkStats::Received NetworkStats::ReceiveTotals() const {
        std::lock_guard lock(receiveMutex);
        return received;
    }

    std::map<uint32_t, uint64_t> NetworkStats::PacketCounts() const {
        std::lock_guard lock(receiveMutex);
        return idCounts;
    }

}
