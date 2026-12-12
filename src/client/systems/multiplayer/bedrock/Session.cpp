#include "client/systems/multiplayer/bedrock/Session.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "network/bedrock/BatchCodec.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/VarInt.hpp"

namespace perlin::bedrock {
    using namespace batchcodec;

    Session::Session(GameSession& owner) : game(owner) {}

    Session::SendResult Session::SendLocked(uint32_t packetId, const std::vector<uint8_t>& body,
                                            bool reliable) {
        if (!net || !net->IsConnected())
            return SendResult::Failed;
        const uint32_t header = wire::PacketHeader{.id = packetId}.Encode();
        const size_t payloadSize = body.size() + wire::VarUint32Size(header);
        const size_t contentSize = wire::VarUint32Size(static_cast<uint32_t>(payloadSize)) + payloadSize;
        const auto compression =
            session::SelectBatchCompression(compressAlgorithm, compressThreshold, contentSize);
        // Send immediately on the caller; no additional queue or batching timer.
        std::vector<uint8_t> content;
        const bool prefixed = compressEnabled && compression == session::BatchCompression::None;
        content.reserve(contentSize + (prefixed ? 1 : 0));
        if (prefixed)
            content.push_back(static_cast<uint8_t>(compression));
        wire::WriteVarUint32(content, static_cast<uint32_t>(payloadSize));
        wire::WriteVarUint32(content, header);
        content.insert(content.end(), body.begin(), body.end());
        std::vector<uint8_t> batch;
        if (!compressEnabled || prefixed) {
            batch = std::move(content);
        } else {
            std::vector<uint8_t> deflated;
            if (compression == session::BatchCompression::Snappy) {
                SnappyCompress(content, deflated);
            } else if (!RawDeflate(content, deflated)) {
                return SendResult::Failed;
            }
            batch.reserve(deflated.size() + 1);
            batch.push_back(static_cast<uint8_t>(compression));
            batch.insert(batch.end(), deflated.begin(), deflated.end());
        }
        if (cipher && cipher->Active()) {
            if (!cipher->EncryptInPlace(batch))
                return SendResult::CipherError;
        }
        const bool sent = reliable ? net->SendReliable(batch) : net->SendUnreliable(batch);
        return sent ? SendResult::Sent : SendResult::Failed;
    }

    bool Session::StartReceive() {
        batchPipelineAttempted = true;
        if (!net || !compressEnabled || cipher || !net->SupportsReceiveWait())
            return false;
        return batchPipeline.Start(*net, [](ReceivedBatch&& incoming) {
            constexpr uint32_t barriers[] = {proto::NetworkSettingsPacket::kId,
                                             proto::ServerToClientHandshakePacket::kId,
                                             proto::TransferPacket::kId, proto::DisconnectPacket::kId};
            return Prepare(std::move(incoming), nullptr, true, barriers);
        });
    }

    void Session::StopReceive() {
        batchPipeline.Stop();
    }

    bool Session::Receive(PreparedBatch& out) {
        if (batchPipeline.Active()) {
            if (batchPipeline.PopOrDecode(*net, out))
                return true;
            if (!batchPipeline.Drained())
                return false;
            // After a codec barrier, only the owner can read subsequent packets.
        }
        ReceivedBatch received;
        if (!net || !net->TryReceiveTimed(received))
            return false;
        out = Prepare(std::move(received), cipher.get(), compressEnabled);
        out.ready = NetworkClock::now();
        return true;
    }

    void Session::ConfigureCompression(uint16_t threshold, uint16_t algorithm) {
        std::lock_guard lock(txMutex);
        compressThreshold = threshold;
        compressAlgorithm = algorithm;
        compressEnabled = true;
    }

    void Session::Disconnect() {
        StopReceive();
        std::lock_guard lock(txMutex);
        if (net)
            net->Disconnect();
        compressEnabled = false;
        compressThreshold = compressAlgorithm = 0;
    }
}
