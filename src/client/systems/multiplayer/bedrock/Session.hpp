#pragma once
#include "network/nethernet/Join.hpp"
#include "client/systems/multiplayer/PackDownloader.hpp"
#include <chrono>
#include <optional>
#include <unordered_map>
#include "network/xbox/Auth.hpp"

#include "network/bedrock/BatchCodec.hpp"
#include "network/bedrock/BatchPipeline.hpp"
#include "network/bedrock/PacketCipher.hpp"
#include "network/Transport.hpp"
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>

namespace perlin {
    struct MovementProtocolTestAccess;
}
namespace perlin::bedrock {
    class GameSession;

    class Handlers;
    // Owns all Bedrock transport/codec state. Receive/negotiation belongs to
    // the session update owner; transmit is serialized by txMutex.
    class Session final {
    public:
        explicit Session(GameSession& game);
        static void PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey);
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

    private:
        friend class GameSession;
        friend class Handlers;
        friend class Interactions;
        friend struct perlin::MovementProtocolTestAccess;
        GameSession& game;

        static std::string BrandFrom(const std::string& engine, const std::string& gameVersion);
        bool SendLoadingScreen(bool start, std::optional<uint32_t> id = std::nullopt);
        bool ConnectWithRetry(const std::string& host, uint16_t port, bool transfer, bool reconnect = false);
        bool ConnectImpl(const std::string& host, uint16_t port, const nethernet::JoinPreference& preference);
        void TraceJoin(const char* stage) const;
        std::chrono::steady_clock::time_point joinStarted{};
        std::string signalingUrl;
        bool firstTerrainReceived = false;
        bool FinishAuthentication();
        void BeginTransfer();
        void ResetForTransfer();
        bool RefreshRealm(std::string& host, uint16_t& port);
        bool IsTransferWorker() const;
        void Update();
        void SetOutdated(int who);
        std::string LoginServerAddress() const;
        bool SendLogin();
        void ResetNegotiation();
        void MountPacks();
        void HandlePackDownload(const PackDownloader::Result& result);
        void FinishPackDownloads();
        void AskForPacks(std::vector<std::string> ids);
        void PollWebPacks();
        void CompletePackNegotiation();
        int PlannedChunkRadius() const;
        bool RequestChunkRadius();
        void AdvertiseCache();
        bool AcknowledgeSpawn();
        void FinishLoadingIfReady();
        bool SendLatencyReply(uint64_t timestamp);
        // Queues a packet for the next Flush().
        bool Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool injected = false);
        // Sends the queued packets as one batch.
        void Flush();
        // Handles the next batch or packet. False when none is waiting.
        bool HandleNext();
        void HandleBatch(PreparedBatch batch);
        void HandlePacket(Packet packet);
        void StartBatchPipeline();
        void StopBatchPipeline();
        void BindSessionPackets();
        void AcknowledgeDimensionIfReady();
        void FinishDimensionChange();

        bool QueueLocked(uint32_t id, const std::vector<uint8_t>& body);
        bool StartReceive();
        bool Receive(PreparedBatch& out);
        void StopReceive();
        void ConfigureCompression(uint16_t threshold, uint16_t algorithm);
        void Disconnect();

        void DispatchPacket(uint32_t id, std::vector<uint8_t> body, bool injected = false);
        void DispatchView(uint32_t id, std::span<const uint8_t> body, std::vector<uint8_t>* owned = nullptr,
                          bool injected = false);
        void ParsePropertySchema(const std::vector<uint8_t>& nbt);
        void ApplyEntityProperties(uint64_t rid, const std::string& type,
                                   const proto::EntityProperties& props);

        struct PropertyDef {
            std::string name;
            int type = 0;
            std::vector<std::string> values;
        };
        std::unordered_map<std::string, std::vector<PropertyDef>> propertySchemas;

        bool serverAuthBreaking = true;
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
        bool disableCacheForRetry = false;
        std::chrono::steady_clock::time_point terrainProgressAt{};
        int terrainProgressColumns = 0;
        uint64_t terrainProgressSections = 0;
        bool terrainProgressAck = false;
        bool packsCompletedSent = false;

        std::unique_ptr<Transport> injectedTransport;
        std::unique_ptr<Transport> net;
        std::unique_ptr<PacketCipher> cipher;
        BatchCodec batchCodec;
        // The packets that wait for the next flush. The chunk worker adds to them too.
        std::vector<uint8_t> outgoing;
        bool batchPipelineAttempted = false;
        std::mutex txMutex;
        // Last: the pipeline joins before the transport or cipher is destroyed.
        BatchPipeline batchPipeline;
    };
}
