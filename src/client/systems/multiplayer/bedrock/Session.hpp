#pragma once

#include "network/bedrock/BatchPipeline.hpp"
#include "network/bedrock/PacketCipher.hpp"
#include "network/Transport.hpp"
#include <cstdint>
#include <memory>
#include <mutex>

namespace perlin {
    class GameSession;
}
namespace perlin::bedrock {
    // Owns all Bedrock transport/codec state. Receive/negotiation belongs to
    // the session update owner; transmit is serialized by txMutex.
    class Session final {
    public:
        Session() = default;
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        enum class SendResult { Sent, Failed, CipherError };

    private:
        friend class perlin::GameSession;
        SendResult SendLocked(uint32_t id, const std::vector<uint8_t>& body, bool reliable);
        bool StartReceive();
        bool Receive(PreparedBatch& out);
        void StopReceive();
        void ConfigureCompression(uint16_t threshold, uint16_t algorithm);
        void Disconnect();

        std::unique_ptr<Transport> injectedTransport;
        std::unique_ptr<Transport> net;
        std::unique_ptr<PacketCipher> cipher;
        bool compressEnabled = false;
        uint16_t compressThreshold = 0;
        uint16_t compressAlgorithm = 0;
        bool batchPipelineAttempted = false;
        std::mutex txMutex;
        // Last: the pipeline joins before the transport or cipher is destroyed.
        BatchPipeline batchPipeline;
    };
}
