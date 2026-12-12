#pragma once
#include <cstdint>
#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

namespace perlin {

    constexpr int kBedrockProtocol = 2259;
    constexpr const char* kBedrockVersion = "1.26.70";
    constexpr int kPreviousBedrockProtocol = 2225;
    constexpr const char* kPreviousBedrockVersion = "1.26.60";
    constexpr int kOldestBedrockProtocol = 944;

    struct NetherNetServerInfo {
        std::string name{};
        int protocol = 0;
        std::string version;
        int advertisedProtocol = 0;
        std::string advertisedVersion{};
        std::string level{};
        int players = 0;
        int maxPlayers = 0;
        int gameType = 0;
    };

    using NetworkClock = std::chrono::steady_clock;
    struct ReceivedBatch {
        std::vector<uint8_t> bytes;
        NetworkClock::time_point received{};
    };
    struct TransportStats {
        // Negative means the transport cannot supply a measurement.
        double rttMs = -1, jitterMs = -1;
        int64_t retransmits = -1;
        size_t bufferedSendBytes = 0, bufferedReceiveBytes = 0;
        int mtu = 0;
        std::string route = "unknown";
    };

    class Transport {
    public:
        virtual ~Transport() = default;

        virtual void Disconnect() = 0;
        virtual bool SendReliable(const std::vector<uint8_t>& data) = 0;
        virtual bool SendUnreliable(const std::vector<uint8_t>& data) = 0;
        virtual bool TryReceive(std::vector<uint8_t>& out) = 0;
        virtual bool TryReceiveTimed(ReceivedBatch& out) {
            if (!TryReceive(out.bytes))
                return false;
            out.received = NetworkClock::now();
            return true;
        }
        // Native transports can wake a receiver without polling frames.
        virtual bool SupportsReceiveWait() const {
            return false;
        }
        virtual bool WaitForData(std::chrono::milliseconds) {
            return false;
        }
        virtual TransportStats Stats() const {
            return {};
        }
        virtual bool IsConnected() const = 0;
        virtual bool IsLocalLoopback() const {
            return false;
        }
        virtual bool HasLivenessTimeout() const {
            return false;
        }
        virtual std::string LastError() const = 0;
        virtual const NetherNetServerInfo& Info() const = 0;
    };

}
