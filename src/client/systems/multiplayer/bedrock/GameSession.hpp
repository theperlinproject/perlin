#pragma once
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/ChunkPipeline.hpp"
#include "client/systems/multiplayer/bedrock/Interactions.hpp"
#include "client/systems/multiplayer/bedrock/Session.hpp"
#include "client/systems/multiplayer/bedrock/inventory/InventoryState.hpp"
#include "network/Transport.hpp"
#include "network/bedrock/ClientIdentity.hpp"
#include "network/bedrock/PacketDispatcher.hpp"
#include "util/Log.hpp"

namespace perlin {
    struct MovementProtocolTestAccess;
    struct ChunkPipelineTestAccess;
}

namespace perlin::bedrock {
    class GameSession final : public perlin::GameSession {
        friend class Session;
        friend struct ChunkPipeline;
        friend class Handlers;
        friend class Interactions;
        friend struct perlin::MovementProtocolTestAccess;
        friend struct perlin::ChunkPipelineTestAccess;

    public:
        GameSession();
        explicit GameSession(BlockPalette& palette);
        ~GameSession() override;

        ChunkPipeline chunkPipeline{*this};
        Interactions bedrockPlayer{*this};

        [[nodiscard]] bool hasBedrockContent() const noexcept override {
            return true;
        }
        [[nodiscard]] SessionEdition gameEdition() const noexcept override {
            return SessionEdition::Bedrock;
        }
        perlin::session::PlayerActions& Actions() override;
        perlin::session::InventoryActions& Inventory() override;
        void PlayEmote(emotes::Id id) override;

        void SetNetherNetSignaling(SignalingRoute route);
        void SetInjectedTransport(std::unique_ptr<Transport> transport);
        void SetEmbeddedAccountCacheKey(std::string loginKey);
        void SetPackDirectory(const std::string& dir);

        bool Connect(const std::string& host, uint16_t port) override;
        void Update() override;
        void FlushPackets() override;
        void StartRequestedTransfer() override;
        void Disconnect() override;
        void Retire() override;
        bool RequestReconnect() override;
        std::string ServerBrand() const override;
        PackDownloader::Progress PackProgress() const override;
        std::vector<PackDownloader::PackFile> ServerPackFiles() const override;

        void WaitChunkWorkIdle();
        bool ChunkWorkIdle() override;
        bool ColumnSettled(int cx, int cz) const override;
        void RequestChunkRadiusNow() override;
        bool PlayerInWorld() const override;
        void RequestChunks(int budget) override;
        void ReloadChunks() override;
        bool ServerAuthoritativeBlockBreaking() const override;
        void NoteBrokenSupport(glm::ivec3 cell, std::vector<std::pair<glm::ivec3, uint16_t>> gone) override;

        std::vector<std::string> ItemNameList() const override;
        std::string ItemName(int id) const override;
        bool MatchesIngredient(const perlin::session::RecipeChoice& choice,
                               const perlin::session::ItemStackInfo& item) const override;
        std::optional<perlin::session::RecipeDetail> InspectRecipe(int index) override;
        std::vector<perlin::session::RecipeEntry> GetRecipes(int side) const override;
        bool TakeHorseOpened() override;
        std::vector<uint8_t> StackTag(int address) const override;
        bool HeldItemUseOnCooldown() const override;
        bool HeldItemIsChargedCrossbow() const override;
        bool CanStartUsingHeldItem(bool inWaterOrRain) const override;
        int HeldItemEnchantLevel(int id) const override;

        bool SendChat(const std::string& message) override;
        bool SendCommand(const std::string& command) override;
        bool SendSettingsCommand(const std::string& command) override;
        bool SendScriptMessage(const std::string& id, const std::string& data) override;
        bool SendSkinUpdate() override;
        // Some servers list the player under another unique id than the one they start with.
        bool IsOwnListEntry(int64_t uid, const std::string& xuid) const;
        bool SendDduiUpdate(const ui::DduiScreen& screen, const std::string& path,
                            const json::Value& value) override;
        bool CloseDduiScreen(uint32_t id, const std::string& reason) override;
        bool SendSignText(int x, int y, int z, bool front, const std::string& text) override;
        void RequestMapIfMissing(int64_t id) override;
        void CloseBook(uint64_t token) override;
        size_t InitialBookPage(uint64_t token) const override;
        void TurnBookPage(uint64_t token, size_t page) override;

        void BeginReplayMode(const std::string& name, uint64_t localRuntimeId, int protocol);
        // Stores the terrain blobs received from now on, and copies the earlier ones in the background.
        // The file is complete once the copy is done, the recording stopped and the store released.
        [[nodiscard]] std::future<void> StartRecordingBlobs(std::shared_ptr<BlobCache> store);
        void StopRecordingBlobs() override;
        void SetReplayBlobs(std::shared_ptr<BlobCache> store);
        void AdoptWorld(perlin::GameSession& source) override;
        void ReplayEpoch(int64_t epoch) override;
        bool ReplayRewindWorld(int64_t epoch) override;
        void InjectClientPacket(uint32_t id, const std::vector<uint8_t>& body) override;
        bool SendRaw(uint32_t id, const std::vector<uint8_t>& body) override;

        template <class P> bool Send(const P& packet) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            std::vector<uint8_t> body;
            if (!net::EncodeChecked(packet, body)) {
                Log("net", "refusing to send malformed {}", P::kName);
                return false;
            }
            return bedrockSession.Transmit(P::kId, body);
        }
        template <class P, class Fn> void On(Fn&& fn) {
            dispatcher.On<P>(std::forward<Fn>(fn));
        }
        template <class P, class Fn> void OnPartial(Fn&& fn) {
            dispatcher.OnPartial<P>(std::forward<Fn>(fn));
        }

    private:
        bool CanUpdate() const;
        net::context::Settings PacketCodecSettings() const;
        void HandleInjected(uint32_t id, const std::vector<uint8_t>& body) override;
        HeldBook ReadHeldBook(OpenBookState& book) const override;
        bool HoldsBook(const OpenBookState& book) const override;
        bool SendBook(const OpenBookState& book, const book::Document& document,
                      std::vector<book::Page> pages, bool sign) override;
        bool AnswerForm(uint32_t id, const std::string* data, bool busy) override;
        perlin::session::ScoreboardView ReadScoreboard() const override;

        void ResetWorldForDimension();
        void ReplayTransfer();
        void ResetPlayerState();
        void ResetSessionItems();
        void ResetCreativeCatalog();

        void OpenLectern(const proto::ContainerOpenPacket& packet);
        void RefreshLectern();
        void ReadLectern(const json::Value& nbt);
        void ClearLectern();
        bool SendLecternPage(size_t spread);

        InventoryState inventoryState{*this};
        net::PacketDispatcher dispatcher;
        SignalingRoute signalingRoute;
        std::unique_ptr<ClientIdentity> identity;
        Session bedrockSession{*this};
        struct LecternWindow {
            proto::WindowID windowId;
            glm::ivec3 position;
            uint64_t world;
            uint64_t token = 0;
            size_t spread = 0;
            size_t pageCount = 0;
            std::string nbt{};
        };
        std::optional<LecternWindow> lectern;
    };

    // For code that only runs in a Bedrock session.
    inline GameSession& Of(perlin::GameSession& session) {
        assert(session.gameEdition() == SessionEdition::Bedrock);
        return static_cast<GameSession&>(session);
    }
    inline const GameSession& Of(const perlin::GameSession& session) {
        assert(session.gameEdition() == SessionEdition::Bedrock);
        return static_cast<const GameSession&>(session);
    }
}
