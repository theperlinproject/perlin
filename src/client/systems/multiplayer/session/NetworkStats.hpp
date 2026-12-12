#pragma once

#include "network/LatencySamples.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>

namespace perlin::session {
    struct NetworkStats {
        struct Received {
            uint64_t packets = 0;
            uint64_t bytes = 0;
            uint32_t lastId = 0;
            int64_t lastPacketMs = 0;
        };

        void ReceivedBedrockPacket(uint32_t id, size_t size);
        void SetJavaTotals(uint64_t bytes, uint64_t packets);
        Received ReceiveTotals() const;
        std::map<uint32_t, uint64_t> PacketCounts() const;

        // Only HandleBatch and its caller UpdateBedrock touch the sub-client count.
        uint64_t otherSubClientPackets = 0;
        std::string lastViolation;
        std::atomic<uint64_t> latencyRequests{0}, latencyReplies{0}, latencyReplyFailures{0};
        std::atomic<uint64_t> txPackets{0};
        std::atomic<uint64_t> txBytes{0};
        std::atomic<uint64_t> rxWireBytes{0};
        std::chrono::steady_clock::time_point diagAt;
        uint64_t diagPrevPackets = 0;
        uint64_t diagPrevOtherSubClientPackets = 0;
        bool diagLostLogged = false;

        LatencySamples receiveLatency, codecLatency, dispatchLatency, transmitLatency;
        std::atomic<float> transportPingMs{-1.0f};
        std::chrono::steady_clock::time_point nextTransportSample{};

    private:
        // Network dispatch and replay injection publish the last packet and its
        // counters together. Never hold this lock across a callback or logging.
        mutable std::mutex receiveMutex;
        Received received;
        std::map<uint32_t, uint64_t> idCounts;
    };
}
