#pragma once

#include "client/systems/camera/CameraEffects.hpp"
#include "client/systems/model/BlockEntities.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/multiplayer/DduiState.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"
#include "client/systems/multiplayer/InventorySnapshots.hpp"
#include "client/systems/multiplayer/ItemCooldowns.hpp"
#include "client/systems/multiplayer/ModChannelQueue.hpp"
#include "client/systems/multiplayer/MoveInput.hpp"
#include "client/systems/multiplayer/MovementSpeedEffect.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "client/systems/multiplayer/TitleTextState.hpp"
#include "client/systems/multiplayer/bedrock/ChunkPipeline.hpp"
#include "client/systems/multiplayer/bedrock/Interactions.hpp"
#include "client/systems/multiplayer/bedrock/Session.hpp"
#include "client/systems/multiplayer/bedrock/handlers/Handlers.hpp"
#include "client/systems/multiplayer/bedrock/inventory/InventoryState.hpp"
#include "client/systems/multiplayer/java/Session.hpp"
#include "client/systems/multiplayer/java/shared/InventoryActions.hpp"
#include "client/systems/multiplayer/java/shared/PlayState.hpp"
#include "client/systems/multiplayer/java/shared/PlayerActions.hpp"
#include "client/systems/multiplayer/java/shared/Screens.hpp"
#include "client/systems/multiplayer/java/shared/WorldActions.hpp"
#include "client/systems/multiplayer/java/shared/packets/PlayPackets.hpp"
#include "client/systems/multiplayer/session/BlockChanges.hpp"
#include "client/systems/multiplayer/session/ConnectionState.hpp"
#include "client/systems/multiplayer/session/LoadingProgress.hpp"
#include "client/systems/multiplayer/session/LocalPlayerState.hpp"
#include "client/systems/multiplayer/session/MovementState.hpp"
#include "client/systems/multiplayer/session/NetworkStats.hpp"
#include "client/systems/multiplayer/session/PacketObservers.hpp"
#include "client/systems/multiplayer/session/ServerUiState.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "client/systems/multiplayer/session/WorldState.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "network/Transport.hpp"
#include "network/XboxAuth.hpp"
#include "network/bedrock/PacketDispatcher.hpp"
#include "network/bedrock/PlayerConstants.hpp"
#include "network/java/1.12.2/Java1122Chunks.hpp"
#include "network/java/1.12.2/Java1122Wire.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaInventory.hpp"
#include "network/java/JavaMovement.hpp"
#include "network/java/JavaTextures.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaWorldEvents.hpp"
#include "protocol/Packets.hpp"
#include "util/Platform.hpp"
#include "util/ServerAddress.hpp"
#include "world/level/Level.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace perlin {

    struct SubChunkData;
    class ClientIdentity;
    class BlockPalette;

    class GameSession {
        friend struct java::PlayState;
        friend class java::WorldActions;
        friend class java::InventoryActions;
        friend class java::PlayerActions;
        friend class java::Screens;
        friend class java::PlayPackets;

        friend class bedrock::Session;
        friend struct bedrock::ChunkPipeline;
        friend struct bedrock::InventoryState;
        friend class bedrock::Handlers;
        friend class bedrock::Interactions;

        friend struct MovementProtocolTestAccess;
        friend struct ChunkPipelineTestAccess;

        BlockPalette& blockPalette;

    public:
        enum class State {
            Disconnected,
            Connecting,
            WaitingNetworkSettings,
            WaitingPlayStatus,
            ResourcePacks,
            InGame,
            Failed,
        };

        GameSession();
        explicit GameSession(BlockPalette& palette);
        ~GameSession();

        GameSession(const GameSession&) = delete;
        GameSession& operator=(const GameSession&) = delete;

        const session::LocalPlayerState& Player() const;
        const session::WorldState& World() const;
        const session::ServerUiState& ServerUi() const;
        const session::MovementState& Movement() const;
        const session::LoadingProgress& Loading() const;

        session::PlayerActions& Actions();
        void PlayEmote(emotes::Id id);
        bool CanPlayEmotes() const;
        session::InventoryActions& Inventory();

        bedrock::ChunkPipeline chunkPipeline{*this};
        bedrock::Interactions bedrockPlayer{*this};
        java::PlayerActions javaPlayer{*this};
        java::InventoryActions javaInventory{*this};
        java::Screens javaScreens{*this};
        java::WorldActions javaWorld{*this};

        // Connection and identity
        using DisconnectInfo = session::DisconnectInfo;

        void SelectJavaVersion(java::Version version);
        bool IsJava() const;
        bool IsJava1122() const;
        // Java 1.9+ combat and dual wielding (1.12.2 and 1.20.1): attack cooldown,
        // shields instead of sword blocking, and an off hand.
        bool IsJavaModernCombat() const;
        void SetProtocolOverride(int protocol, std::string version);
        // Whether to join a server on an older Minecraft version, with a warning, or refuse it.
        void SetJoinOlderServers(bool on);
        void SetNetherNetSignaling(SignalingRoute route);
        void SetInjectedTransport(std::unique_ptr<Transport> transport);
        void SetFriendLease(std::shared_ptr<friendworld::Lease> lease);
        void SetAccount(std::shared_ptr<xbox::Account> a, std::string loginKey = {});
        void SetEmbeddedAccountCacheKey(std::string loginKey);
        void SetPlayerName(const std::string& name);
        const std::string& PlayerName() const;
        void SetSkin(LoadedSkin loaded);
        const LoadedSkin& Skin() const;

        bool Connect(const std::string& host, uint16_t port);
        void FailConnect(std::string error);
        void Update();
        void Disconnect();
        // Retirement is sticky: an abandoned session must never publish another world.
        void CancelConnect() noexcept;
        bool Cancelled() const noexcept;
        void Retire();
        bool RequestReconnect();
        bool Transferring() const;

        State GetState() const;
        std::string LastError() const;
        DisconnectInfo GetDisconnectInfo() const;
        std::string ServerAddress() const;
        std::string ServerBrand() const;
        int ServerProtocol() const;
        std::string GameVersion() const;
        float TransportPingMs() const;
        uint64_t PacketsSent() const;
        uint64_t PacketsReceived() const;
        uint64_t BytesSent() const;
        uint64_t BytesReceived() const;

        void SetPackDirectory(const std::string& dir);
        PackDownloader::Progress PackProgress() const;
        std::vector<PackDownloader::PackFile> ServerPackFiles() const;

        // World and chunks
        using WorldSettings = session::WorldSettings;
        using BlockCrack = session::BlockCrack;

        Level& NetLevel();
        BlockEntityStore& BlockEntities();
        const BlockEntityStore& BlockEntities() const;
        entity::EntityTracker& Entities();
        CameraEffects& Camera();
        void AdoptWorld(GameSession& source);
        void WaitChunkWorkIdle();
        bool ChunkWorkIdle();
        bool ColumnSettled(int cx, int cz) const;
        void NoteModChunk(bool loaded, int x, int z) const;
        bool TakeBlockNamesLearned();
        bool ServerAuthoritativeBlockBreaking() const;
        void NoteBrokenSupport(int x, int y, int z, std::vector<std::pair<int, uint16_t>> above);
        std::vector<BlockCrack> Cracks();
        void ClearCrack(int x, int y, int z);

        void SetChunkRadius(int r);
        void RequestChunkRadiusNow();
        void SetNearRadius(int r);
        int NearRadius() const;
        void SetMaxViewDistance(int r);
        void SetEmbeddedPaused(bool paused);
        void SetDayCycle(bool running);
        void NoteClock(int64_t time, bool paused);
        void NoteTime(int64_t totalOrTod);

        // Local player
        using Vitals = session::Vitals;
        using EffectState = session::EffectState;
        using EffectUpdate = session::EffectUpdate;
        using MovementAttributeState = session::MovementAttributeState;
        using AttributeUpdate = session::AttributeUpdate;
        using FreezeUpdate = session::FreezeUpdate;
        using MotionUpdate = session::MotionUpdate;
        using ServerMovementEffect = session::ServerMovementEffect;

        Vitals GetVitals() const;
        void ClearDeath();
        void ApplyGameTypeAbilities(int worldGameType);
        // Protocol 5 is "default", not Survival. Resolve it once here for all
        // UI, inventory, player physics and mod consumers of the local mode.
        int GameType() const;
        bool Spectator() const;
        bool NoClip() const;
        bool TakeChargedItemUseReset();
        bool TakeServerStoppedUsingItem();
        std::vector<EffectState> GetEffects() const;
        std::vector<EffectUpdate> TakeEffectUpdates();
        std::vector<ServerMovementEffect> TakeMovementEffects();

        static bool IsMovementAttribute(std::string_view name);
        static void ApplyMovementAttribute(MovementAttributeState& state,
                                           const proto::PlayerAttributesEntry& entry,
                                           std::span<const EffectState> effects);
        void ApplyAttributeUpdate(const AttributeUpdate& update);
        std::vector<AttributeUpdate> TakeAttributeUpdates();
        std::vector<FreezeUpdate> TakeFreezeUpdates();
        float PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength = std::nullopt,
                                     std::span<const EffectState> effects = {});
        static float PredictedMovementSpeed(MovementAttributeState& state, bool sprinting,
                                            std::optional<float> freezeStrength = std::nullopt,
                                            std::span<const EffectState> effects = {});
        float PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength,
                                     MovementAttributeState& snapshot,
                                     std::span<const EffectState> effects = {});

        // Movement and vehicles
        using PlayerPose = session::PlayerPose;
        using MoveInput = movement::MoveInput;
        using ServerMotion = session::ServerMotion;
        using VehicleCorrection = session::VehicleCorrection;

        void SetPose(float x, float y, float z, float yaw, float pitch);
        bool TakeServerMotion(ServerMotion& out);
        void QueueInputFlag(uint32_t flag);
        void EndBlockActionTick();
        void ArmPredictionSync();
        void SetPredictedVehicle(uint64_t runtime);
        std::optional<std::array<float, 3>> OwnSeatOffset() const;
        entity::BedrockRiderRotation OwnRiderRotation() const;
        bool TakeVehicleCorrection(VehicleCorrection& out);

        // Inventory and equipment
        using ItemStackInfo = session::ItemStackInfo;
        using InventoryView = session::InventoryView;
        using CreativeGroup = session::CreativeGroup;
        using CreativeItem = session::CreativeItem;
        using CreativeCatalog = session::CreativeCatalog;
        using RecipeEntry = session::RecipeEntry;

        void PumpInventory();
        bool InventoryIsOpen() const;
        InventoryView GetInventory() const;
        EquipmentSnapshot<ItemStackInfo> GetEquipment() const;
        std::array<ItemStackInfo, 4> GetArmor() const;
        ItemStackInfo GetArmorItem(unsigned slot) const;
        std::vector<std::string> ItemNameList();
        CreativeCatalog Creative() const;
        uint32_t CreativeVersion() const;
        std::vector<RecipeEntry> GetRecipes(int side) const;
        static bool IsCraftAddr(int a);
        bool DropInventorySlot(int slot, bool whole);

        bool TakeWorkbenchOpened();
        bool WorkbenchOpen() const;
        bool TakeHorseOpened();
        bool HorseOpen() const;
        int64_t InventoryHorseEntity() const;
        bool TakeChestOpened();
        bool ChestOpen() const;

        std::atomic<bool> previewOffhand{false};
        bool BedrockOffhandParity() const { return !IsJava() && previewOffhand.load(); }
        void SetUseOffhand(bool v);
        bool UsingOffhand() const;
        void SetAttackOffhand(bool v);
        void TickItemCooldowns();
        int32_t ItemCooldownTicks(std::string_view itemName) const;
        float ItemCooldownProgress(std::string_view itemName) const;
        bool ItemUseOnCooldown(std::string_view itemName) const;
        bool ItemAttackOnCooldown(std::string_view itemName) const;
        bool HeldItemUseOnCooldown() const;
        bool HeldItemIsChargedCrossbow() const;
        // Item startup gates only. The caller supplies its water/rain state and
        // keeps attempted transactions independent from local use prediction.
        bool CanStartUsingHeldItem(bool inWaterOrRain) const;
        int HeldItemEnchantLevel(int id) const;
        int WaterWalkSpeedEnchant() const;
        int SoulSpeedEnchant() const;
        int SwiftSneakEnchant() const;

        // Messages and events
        // Script messages (ScriptMessagePacket): the carrier of the Perlin mod channel. The server
        // sends "perlin:<channel>" ones to client mods; the rest are the scripting API's own.
        using ScriptMessage = ModChannelQueue::Message;
        using SoundRequest = session::SoundRequest;
        using ParticleEvent = session::ParticleEvent;

        bool SendChat(const std::string& message);
        std::vector<java::RichChat> TakeChat();
        bool SendCommand(const std::string& command);
        bool SendSettingsCommand(const std::string& command);
        bool SendScriptMessage(const std::string& id, const std::string& data);
        std::vector<ScriptMessage> TakeScriptMessages();
        bool SendSkinUpdate();
        std::vector<SoundRequest> TakeSounds();
        std::vector<ParticleEvent> TakeParticles();

        // Server interface
        using ServerForm = session::ServerForm;
        using BossBar = session::BossBar;
        using ScoreRow = session::ScoreRow;
        using ScoreboardView = session::ScoreboardView;
        using ServerToast = session::ServerToast;
        using ScreenAnimation = session::ScreenAnimation;
        using TitleText = TitleTextState;
        using TabPlayer = session::TabPlayer;
        using LocatorWaypoint = session::LocatorWaypoint;
        using SignEditRequest = session::SignEditRequest;
        using MapView = session::MapView;
        using NpcDialogueView = session::NpcDialogueView;
        using TradeView = session::TradeView;
        static constexpr int kTotemScreenAnimation = 1000;

        bool TakeServerForm(ServerForm& out);
        bool TakeFormClosed();
        bool SendFormResponse(uint32_t id, const std::string* data, bool busy);
        bool SendServerSettingsRequest();
        bool TakeDduiScreen(ui::DduiScreen& out);
        bool SendDduiUpdate(const ui::DduiScreen& screen, const std::string& path, const json::Value& value);
        bool CloseDduiScreen(uint32_t id, const std::string& reason);
        bool TakeSignRequest(SignEditRequest& out);
        bool SendSignText(int x, int y, int z, bool front, const std::string& text);
        bool TakeNpcDialogue(NpcDialogueView& out);
        bool TakeTrade(TradeView& out);
        int WindowProperty(int window, int property, int fallback) const;

        bool OpenHeldBook();
        bool TakeBook(book::Document& out);
        bool BookOpen(uint64_t token) const;
        void CancelBook(uint64_t token);
        bool FinishBook(const book::Document& document, bool sign);
        bool RunBookCommand(uint64_t token, size_t page, size_t action);

        void TickServerGui();
        void ResetServerGui();
        std::vector<BossBar> BossBars() const;
        std::shared_ptr<const ScoreboardView> ScoreboardSnapshot() const;
        ScoreboardView Scoreboard() const;
        TitleText GetTitleText() const;
        ScreenAnimation TakeScreenAnimation();
        bool TakeCreditsRequest();
        bool TakeToast(ServerToast& out);
        bool TakePickItemNotice(GuiDataState::Notice& out);
        std::optional<MapView> Map(int64_t id) const;
        void RequestMapIfMissing(int64_t id);
        int OwnPermission() const;

        // Local actors
        uint64_t SpawnLocalActor(const std::string& owner, const entity::LocalActor& actor);
        bool UpdateLocalActor(const std::string& owner, uint64_t id, const entity::LocalActor& actor);
        bool RemoveLocalActor(const std::string& owner, uint64_t id);
        std::optional<entity::LocalActor> FindLocalActor(const std::string& owner, uint64_t id) const;
        std::vector<std::pair<uint64_t, entity::LocalActor>> LocalActors(const std::string& owner) const;
        void SweepLocalActors(const std::set<std::string>& running);
        void ClearLocalActors();

        // Packet observers and replay
        using PacketHandler = session::PacketObservers::PacketHandler;
        using RecordTap = session::PacketObservers::RecordTap;
        using SentTap = session::PacketObservers::SentTap;
        using ReplayClientEvent = session::ReplayClientEvent;

        void SetPacketHandler(PacketHandler h);
        void SetDroppedPackets(std::vector<uint32_t> ids);
        void SetDroppedOutgoing(std::vector<uint32_t> ids);
        std::vector<std::pair<uint32_t, uint32_t>> PacketCounts();
        static const char* PacketName(uint32_t id);
        bool SendRaw(uint32_t id, const std::vector<uint8_t>& body);
        void InjectIncoming(uint32_t id, const std::vector<uint8_t>& body);
        void SetRecordTap(RecordTap t);
        void SetSentTap(SentTap t);

        void BeginReplayMode(const std::string& name, uint64_t localRuntimeId, int protocol);
        bool IsReplay() const;
        void ReplayEpoch(int64_t epoch);
        bool ReplayCanRewind(int64_t epoch) const;
        bool ReplayRewindWorld(int64_t epoch);
        void ReplaySelectSlot(int slot);
        void InjectClientPacket(uint32_t id, const std::vector<uint8_t>& body);
        void TakeReplayClientEvents(std::vector<ReplayClientEvent>& out);

        // Typed Bedrock packets
        template <class P> bool Send(const P& packet) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            std::vector<uint8_t> body;
            if (!net::EncodeChecked(packet, body)) {
                std::cout << "[net] refusing to send malformed " << P::kName << std::endl;
                return false;
            }
            return bedrockSession.Transmit(P::kId, body, true);
        }

        template <class P> bool SendUnreliable(const P& packet) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            std::vector<uint8_t> body;
            if (!net::EncodeChecked(packet, body)) {
                std::cout << "[net] refusing to send malformed " << P::kName << std::endl;
                return false;
            }
            return bedrockSession.Transmit(P::kId, body, false);
        }

        template <class P, class Fn> void On(Fn&& fn) {
            dispatcher.On<P>(std::forward<Fn>(fn));
        }

        template <class P, class Fn> void OnPartial(Fn&& fn) {
            dispatcher.OnPartial<P>(std::forward<Fn>(fn));
        }

    private:
        bool CanUpdate() const;
        void SetDisconnectInfo(int reason, const std::string& message, bool lost);

        net::context::Settings PacketCodecSettings() const;

        void RecordLocalActor(uint64_t id, bool removed, const entity::LocalActor& actor = {});

        void ResetWorldForDimension();
        void DropFormsForWorldChange();
        void ResetPlayerState();
        void ResetLocalPlayer();
        void ResetSessionItemsLocked();
        void ResetActiveEffectsLocked();
        void ResetCreativeCatalogLocked();
        void ResetMovementProtocolState();
        void QueueTeleportAcknowledgment();
        proto::Vec3F HeadPos(const float fallback[3]) const;
        void QueueServerMotion(ServerMotion motion);
        void NoteHurt();
        void NoteKnockback(float vx, float vz);

        using CrackState = session::BlockChanges::CrackState;

        using OpenBookState = session::ServerUiState::OpenBookState;
        void QueueSignEditor(int x, int y, int z, bool front);
        void PushChat(const std::string& line);
        void PushRichChat(java::RichChat line);
        void PushSound(SoundRequest request);
        void PushParticle(ParticleEvent event);

        using ActiveEffect = session::LocalPlayerState::ActiveEffect;

        BlockEntityStore blockEntities;
        CameraEffects cameraEffects;
        mutable std::mutex worldExtraMutex;

        session::ServerUiState serverUi;
        session::EventInbox inbox;
        ModChannelQueue scriptMessages;
        session::LocalPlayerState playerState;
        bedrock::InventoryState inventoryState{*this};
        net::PacketDispatcher dispatcher;
        session::WorldState worldState;
        session::LoadingProgress loadProgress;
        session::ConnectionState connectionState;
        bedrock::Session bedrockSession{*this};
        std::unique_ptr<java::session::Session> javaSession;
        java::PlayState javaPlay{*this};
        java::PlayPackets javaPackets{*this};

        SignalingRoute signalingRoute;
        std::unique_ptr<ClientIdentity> identity;
        std::atomic<State> state{State::Disconnected};
        std::string lastError;
        session::PacketObservers observers;
        Level netLevel;
        std::atomic<bool> blockNamesLearned{false};
        session::BlockChanges blockChanges;

        std::string playerName = "Perlin";
        LoadedSkin skin;
        entity::EntityTracker entities;
        mutable std::mutex localActorMutex;
        struct OwnedLocalActor {
            std::string owner;
            entity::LocalActor actor;
        };
        std::map<uint64_t, OwnedLocalActor> localActors;
        std::shared_ptr<xbox::Account> account;
        session::MovementState motionState;
        session::NetworkStats networkStats;

        mutable std::mutex statusMutex;
        session::InventoryWindow inventoryWindow;
        std::atomic<bool> useOffhand{false};
        std::atomic<bool> attackOffhand{false};
        InventoryView inventory;
        CreativeCatalog creative;
    };

}
