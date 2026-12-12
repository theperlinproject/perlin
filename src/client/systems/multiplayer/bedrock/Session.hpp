#pragma once
#include "network/NetherNetJoin.hpp"
#include "client/systems/multiplayer/PackDownloader.hpp"
#include <atomic>
#include <optional>
#include <unordered_map>
#include "network/XboxAuth.hpp"

#include "network/bedrock/BatchPipeline.hpp"
#include "network/bedrock/PacketCipher.hpp"
#include "network/Transport.hpp"
#include <cstdint>
#include <memory>
#include <mutex>

namespace perlin {
    class GameSession;
    struct MovementProtocolTestAccess;
}
namespace perlin::bedrock {
    class Handlers;
    // Owns all Bedrock transport/codec state. Receive/negotiation belongs to
    // the session update owner; transmit is serialized by txMutex.
    class Session final {
    public:
        explicit Session(GameSession& game);
        static void PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey);
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        enum class SendResult { Sent, Failed, CipherError };

    private:
        friend class perlin::GameSession;
        friend class Handlers;
        friend class Interactions;
        friend struct perlin::MovementProtocolTestAccess;
        GameSession& game;

        static std::string BrandFrom(const std::string& engine, const std::string& gameVersion);
        bool SendLoadingScreen(bool start, std::optional<uint32_t> id = std::nullopt);
        bool ConnectWithRetry(const std::string& host, uint16_t port, bool transfer);
        bool ConnectImpl(const std::string& host, uint16_t port, const nethernet::JoinPreference& preference);
        bool FinishAuthentication();
        void BeginTransfer();
        void ResetForTransfer();
        bool IsTransferWorker() const;
        void Update();
        void SetOutdated(int who);
        bool SendLogin();
        void ResetNegotiation();
        void MountPacks();
        void HandlePackDownload(const PackDownloader::Result& result);
        void CompletePackNegotiation();
        bool RequestChunkRadius();
        void AdvertiseCache();
        bool AcknowledgeSpawn();
        void FinishLoadingIfReady();
        bool SendLatencyReply(uint64_t timestamp);
        bool Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable);
        void HandleBatch(PreparedBatch batch);
        void StartBatchPipeline();
        void StopBatchPipeline();
        void BindSessionPackets();
        void FinishDimensionChange();

        SendResult SendLocked(uint32_t id, const std::vector<uint8_t>& body, bool reliable);
        bool StartReceive();
        bool Receive(PreparedBatch& out);
        void StopReceive();
        void ConfigureCompression(uint16_t threshold, uint16_t algorithm);
        void Disconnect();

        void DispatchPacket(uint32_t id, const std::vector<uint8_t>& body, bool injected = false);
        void ParsePropertySchema(const std::vector<uint8_t>& nbt);
        void ApplyEntityProperties(uint64_t rid, const std::string& type,
                                   const proto::EntityProperties& props);

        struct PropertyDef {
            std::string name;
            int type = 0;
            std::vector<std::string> values;
        };
        mutable std::mutex propertyMutex;
        std::unordered_map<std::string, std::vector<PropertyDef>> propertySchemas;

        std::atomic<bool> serverAuthBreaking{true};
        mutable std::mutex brandMutex;
        std::string serverBrand;
        std::string lastSentSkinName;

        struct OrbPickup {
            uint64_t timeMs = 0;
            float x = 0;
            float y = 0;
            float z = 0;
        };
        OrbPickup lastOrb;

        PackDownloader packs;
        bool cacheStatusSent = false;
        bool packsCompletedSent = false;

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
