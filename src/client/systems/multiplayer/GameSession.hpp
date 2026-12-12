#pragma once
#include <tuple>
#include "util/ServerAddress.hpp"
#include "network/JavaConnection.hpp"
#include "network/Java1201.hpp"
#include "network/Java1201Chat.hpp"
#include "network/Java1201Pack.hpp"
#include "network/Java1201Play.hpp"
#include "client/systems/multiplayer/java/Session.hpp"
#include "client/systems/multiplayer/bedrock/Session.hpp"
#include "network/JavaChat.hpp"
#include "network/JavaMovement.hpp"
#include "network/Java1122Wire.hpp"
#include "network/Java1122Combat.hpp"
#include "network/Java1122Chunks.hpp"
#include "network/Java1122Extras.hpp"
#include "network/JavaEntityMetadata.hpp"
#include "network/JavaInventory.hpp"
#include "network/JavaTeams.hpp"
#include "network/JavaTextures.hpp"
#include "network/JavaWorldEvents.hpp"
#include "network/JavaPlayState.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "client/systems/multiplayer/TitleTextState.hpp"
#include "network/FriendWorld.hpp"
#include "client/systems/model/CommandInfo.hpp"
#include "world/level/Level.hpp"
#include "world/level/chunk/ChunkLoadOrder.hpp"
#include "network/PacketDispatcher.hpp"
#include "protocol/Packets.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "network/XboxAuth.hpp"
#include "network/Transport.hpp"
#include "network/BatchPipeline.hpp"
#include "network/LatencySamples.hpp"
#include "util/ThreadPool.hpp"
#include "util/Platform.hpp"
#include "util/SnapshotCache.hpp"
#include "network/PacketCipher.hpp"
#include "network/PlayerConstants.hpp"
#include "client/systems/multiplayer/MoveInput.hpp"
#include "client/systems/multiplayer/MovementSpeedEffect.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"
#include "client/systems/multiplayer/InventoryTransactions.hpp"
#include "client/systems/multiplayer/InventorySnapshots.hpp"
#include "network/JavaWindows.hpp"
#include "client/systems/multiplayer/ItemCooldowns.hpp"
#include "client/systems/multiplayer/RecipeUnlocks.hpp"
#include "client/systems/multiplayer/GuiDataState.hpp"
#include "client/systems/multiplayer/DduiState.hpp"
#include "client/systems/multiplayer/BookDocument.hpp"
#include "client/systems/multiplayer/ModChannelQueue.hpp"

using EC_KEY = struct ec_key_st;
#include "client/systems/multiplayer/PackDownloader.hpp"

#include "client/systems/model/BlockEntities.hpp"
#include "client/systems/camera/CameraEffects.hpp"
#include <array>
#include <utility>
#include <condition_variable>
#include <deque>
#include <optional>
#include <atomic>
#include <future>
#include <iostream>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace perlin {

    struct SubChunkData;
    class ClientIdentity;
    class BlockPalette;

    class GameSession {
        BlockPalette& blockPalette;
        friend struct MovementProtocolTestAccess;
        friend struct ChunkPipelineTestAccess;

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

        using PacketHandler = std::function<void(uint32_t id, const std::vector<uint8_t>& body)>;

        GameSession();
        explicit GameSession(BlockPalette& palette);
        ~GameSession();

        GameSession(const GameSession&) = delete;
        GameSession& operator=(const GameSession&) = delete;

        const std::string& PlayerName() const { return playerName; }
        std::string WorldName() const {
            std::lock_guard lock(worldNameMutex);
            return worldName;
        }
        void SetPlayerName(const std::string& name) {
            playerName = name.empty() ? std::string("Perlin") : name;
        }
        void SetNetherNetSignaling(SignalingRoute route) { signalingRoute = route; }
        void FailConnect(std::string error) {
            lastError = std::move(error);
            state = State::Failed;
        }
        void SetInjectedTransport(std::unique_ptr<Transport> transport) {
            bedrockSession.injectedTransport = std::move(transport);
        }
        void SetFriendLease(std::shared_ptr<friendworld::Lease> lease) { friendLease = std::move(lease); }
        void SetSkin(LoadedSkin loaded) { skin = std::move(loaded); }
        const LoadedSkin& Skin() const { return skin; }
        entity::EntityTracker& Entities() { return entities; }
        void SetAccount(std::shared_ptr<xbox::Account> a, std::string loginKey = {}) {
            account = std::move(a);
            accountKey = std::move(loginKey);
        }
        void SetEmbeddedAccountCacheKey(std::string loginKey) { SetAccount(nullptr, std::move(loginKey)); }
        static void PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey);
        // Whether to join a server on an older Minecraft version, with a warning, or refuse it.
        void SetJoinOlderServers(bool on) { joinOlderServers = on; }
        void SetChunkRadius(int r) {
            chunkRadius =
                platform::kAndroidArm32 ? std::clamp(r, 2, platform::kAndroidArm32MaxRenderDistance) : r;
        }
        int RequestedRadius() const { return chunkRadius; }
        void SetProtocolOverride(int protocol, std::string version) {
            protocolOverride = protocol;
            versionOverride = std::move(version);
        }
        void RequestChunkRadiusNow() { SendRequestChunkRadius(); }
        void SetNearRadius(int r) { nearRadius = r; }
        int NearRadius() const { return nearRadius; }
        void SetMaxViewDistance(int r) { maxViewDistance = r; }
        int GrantedRadius() const { return grantedRadius.load(); }

        bool Connect(const std::string& host, uint16_t port);
        void SelectJava189() { SelectJavaVersion(java::Version::Release189); }
        void SelectJavaVersion(java::Version version);
        bool IsJava1122() const { return javaSession && javaSession->Protocol() == java::Version::Release1122; }
        bool IsJava() const { return static_cast<bool>(javaSession); }
        java::v763::Dimension JavaDimension() const;
        float JavaMiningProgress(uint16_t state, const physics::java189::MiningConditions& input) const;
        void SetJavaBiomeName(uint8_t id, const std::string& name);
        void SetJavaProfileId(std::string uuid);
        void PrepareJavaChat(const std::string& token);
        void SetJavaAuthorization(java::Connection::Authorize authorize) {
            javaAuthorize = std::move(authorize);
        }
        void SetJavaProfileTextures(java::Textures textures) { javaOwnTextures = std::move(textures); }
        bool SendJava(uint32_t id, const java::Writer& packet);
        bool SendJava1122(const java::v1122::Packet& packet);
        std::array<double, 3> JavaPosition() const { return javaPosition; }
        bool SendJavaMove(const movement::MoveInput& input);
        bool SendJavaAbilities(bool flying);
        bool SendJavaDig(uint32_t action, int x, int y, int z, int face);
        bool SendJavaPlace(int x, int y, int z, int face, const float click[3]);
        void PredictJavaBreak(int x, int y, int z);
        void PredictJavaPlace(int x, int y, int z, uint16_t state);
        // ItemStack.stackSize changes made by the client before the server's slot update.
        void JavaAdjustHeld(int delta, bool offhand = false);
        void SetJavaLocalAppearance(bool enabled) { javaLocalAppearance = enabled; }
        // Java 1.8.9 PlayerControllerMP packet operations. Each interaction first calls
        // JavaSyncHeldItem (syncCurrentPlayItem), as the reference controller does.
        void JavaTickStart();
        void JavaTickAttackCooldown();
        void JavaResetAttackCooldown();
        bool JavaSprintAttackBonus() const;
        bool JavaAllied(const std::string& member) const;
        float JavaAttackStrength(float partial = 0.0f, bool* slowAttack = nullptr) const;
        size_t JavaAttachedRocketCount() const;
        java::v1122::AdvancementState JavaAdvancements() const;
        bool JavaSelectAdvancementTab(const std::optional<std::string>& tab);
        bool JavaSetRecipeBookSettings(bool open, bool filter);
        bool JavaMarkRecipeShown(uint32_t recipe);
        bool JavaRequestRecipe(uint8_t window, uint32_t recipe, bool all);
        void JavaSyncHeldItem();
        bool SendJavaDigging(int action, int x, int y, int z, int face);
        bool SendJavaAttack(uint64_t target);
        bool SendJavaInteractAt(uint64_t target, float x, float y, float z, bool offhand = false);
        bool SendJavaInteract(uint64_t target, bool offhand = false);
        bool SendJavaBlockPlacement(int x, int y, int z, int face, float hitX, float hitY, float hitZ,
                                    bool offhand = false);
        bool SendJavaUseItem(bool offhand = false, std::optional<java::PositionLook> current = std::nullopt);
        bool SendJavaSwing(bool offhand = false);
        bool SendJavaReleaseItem();
        bool SendJavaHorseJump(int power);
        bool SendJavaStartElytra();
        bool SendJavaCreativeSlot(int slot, const java::Slot& item);
        java::Slot JavaHeldStack() const;
        bool JavaPickBlock(int x, int y, int z);
        bool JavaPickEntity(uint64_t target);
        bool JavaPickItem(int item, int damage);
        java::Slot JavaInventoryStack(int playerSlot) const;
        bool JavaInvulnerable() const { return javaInvulnerable; }
        void JavaAdjustFlySpeed(float delta) {
            flySpeed = std::clamp(flySpeed + delta, 0.0f, 0.2f);
            ++abilitiesSeq;
        }
        // The local entity data watcher can independently change its sprint bit.
        int TakeJavaSprintState() { return javaSprintState.exchange(-1); }
        float JavaMovementSpeed() const {
            std::lock_guard lock(attrMutex);
            return javaMovementAttribute.Speed();
        }
        void SetJavaSprintingAttribute(bool sprint) {
            std::lock_guard lock(attrMutex);
            javaMovementAttribute.SetSprinting(sprint);
        }
        bool JavaRidingHorse() const;
        void SetJavaLookBlock(std::optional<std::array<int, 3>> block) {
            std::lock_guard lock(worldExtraMutex);
            javaLookBlock = block;
        }
        // Last C03 rotation sent, unwrapped as EntityPlayerSP.rotationYaw.
        float JavaReportedYaw() const { return javaSession ? javaSession->ReportedYaw() : 0.f; }
        void Disconnect();
        // Retirement is sticky: an abandoned session must never publish another world.
        void CancelConnect() noexcept { cancelled.store(true, std::memory_order_release); }
        bool Cancelled() const noexcept { return cancelled.load(std::memory_order_acquire); }
        void Retire();
        void SetPackDirectory(const std::string& dir) { packs.SetDirectory(dir); }
        std::vector<PackDownloader::PackFile> ServerPackFiles() const { return packs.Files(); }
        bool Transferring() const { return transferring; }
        bool FlatWorld() const { return flatWorld; }
        // Changes with every StartGame, across sessions too: the local player starts over in a new world
        // instead of keeping the position it had in the last one.
        uint64_t WorldSerial() const { return worldSerial.load(std::memory_order_acquire); }
        bool Hardcore() const { return hardcore; }

        void Update();

        template <class P> bool Send(const P& packet) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            std::vector<uint8_t> body;
            if (!net::EncodeChecked(packet, body)) {
                std::cout << "[net] refusing to send malformed " << P::kName << std::endl;
                return false;
            }
            return Transmit(P::kId, body, true);
        }
        template <class P> bool SendUnreliable(const P& packet) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            std::vector<uint8_t> body;
            if (!net::EncodeChecked(packet, body)) {
                std::cout << "[net] refusing to send malformed " << P::kName << std::endl;
                return false;
            }
            return Transmit(P::kId, body, false);
        }

        template <class P, class Fn> void On(Fn&& fn) { dispatcher.On<P>(std::forward<Fn>(fn)); }
        template <class P, class Fn> void OnPartial(Fn&& fn) {
            dispatcher.OnPartial<P>(std::forward<Fn>(fn));
        }

        struct PlayerPose {
            float x = 0, y = 0, z = 0;
            float yaw = 0, pitch = 0, headYaw = 0;
            bool onGround = false;
            bool known = false;
        };
        PlayerPose GetPose() const { return pose; }
        uint64_t GetRuntimeId() const { return runtimeId; }
        bool SendPlayerAuthInput();
        bool SendPlayerAuthInputBlockAction(uint32_t action, int bx, int by, int bz, int face);
        void EndBlockActionTick() {
            std::lock_guard lock(pendingInputMutex);
            blockActionGroup++;
        }
        void EndItemUseOn();
        bool TakeBlockNamesLearned() { return blockNamesLearned.exchange(false); }
        bool ServerAuthoritativeBlockBreaking() const { return serverAuthBreaking.load(); }
        std::string ServerBrand() const {
            std::lock_guard lock(brandMutex);
            return serverBrand;
        }
        static std::string BrandFrom(const std::string& engine, const std::string& gameVersion);

        struct ServerForm {
            uint32_t id = 0;
            std::string json;
        };
        struct BossBar {
            int64_t id = 0;
            std::string title;
            float progress = 1.0f;
            uint8_t color = 0;
            uint8_t overlay = 0;
        };
        struct ScoreRow {
            std::string name;
            int32_t score = 0;
            int64_t order = 0;
        };
        struct ScoreboardView {
            bool visible = false;
            std::string title;
            bool descending = true;
            std::vector<ScoreRow> rows;
        };
        struct ServerToast {
            std::string title, message;
        };
        bool TakeServerForm(ServerForm& out);
        bool OpenHeldBook();
        bool TakeBook(book::Document& out);
        bool BookOpen(uint64_t token) const;
        void CancelBook(uint64_t token);
        bool FinishBook(const book::Document& document, bool sign);
        bool RunBookCommand(uint64_t token, size_t page, size_t action);

        bool TakeDduiScreen(ui::DduiScreen& out);
        bool ReadDduiScreen(const ui::DduiScreen& screen, json::Value& out, uint64_t& revision) const;
        bool DduiScreenIsOpen(uint32_t id) const;
        bool SendDduiUpdate(const ui::DduiScreen& screen, const std::string& path, const json::Value& value);
        bool CloseDduiScreen(uint32_t id, const std::string& reason);
        bool TakeFormClosed() { return formClosed.exchange(false); }
        bool SendFormResponse(uint32_t id, const std::string* data, bool busy);
        bool SendServerSettingsRequest();
        std::vector<BossBar> BossBars() const;
        std::shared_ptr<const ScoreboardView> ScoreboardSnapshot() const;
        ScoreboardView Scoreboard() const { return *ScoreboardSnapshot(); }
        bool TakeToast(ServerToast& out);
        bool TakePickItemNotice(GuiDataState::Notice& out);
        GuiDataState::Flash PickItemFlash() const;
        void TickServerGui();
        void ResetServerGui();
        struct InventoryUiOptions {
            int32_t leftTab = 0, rightTab = 0;
            bool filtering = false;
            int32_t layout = 0, craftingLayout = 0;
            uint64_t serial = 0;
        };
        struct FurnaceUiOptions {
            int32_t leftTab = 0;
            bool filtering = false;
            int32_t layout = 0;
            uint64_t serial = 0;
        };
        InventoryUiOptions GetInventoryUiOptions() const;
        FurnaceUiOptions GetFurnaceUiOptions(int type) const;
        uint32_t InputLocks() const { return inputLocks.load(); }
        bool IsImmobile() const { return immobile.load(); }
        uint32_t HiddenHud() const { return hiddenHud.load(); }
        std::atomic<bool> serverAuthBreaking{true};
        mutable std::mutex brandMutex;
        std::string serverBrand;

        using BlockActionData = movement::BlockActionData;
        using MoveInput = movement::MoveInput;
        bool SendMoveInput(const MoveInput& input);

        struct VehicleCorrection {
            uint64_t tick = 0;
            float pos[3] = {0, 0, 0};
            float delta[3] = {0, 0, 0};
            float rotation[2] = {0, 0};
            std::optional<float> angularVelocity;
            bool onGround = false;
        };
        bool TakeVehicleCorrection(VehicleCorrection& out);
        std::optional<std::array<float, 3>> OwnSeatOffset() const {
            std::lock_guard lock(attrMutex);
            return ownSeatOffset;
        }

        std::string OwnNameTag() const {
            std::lock_guard lock(attrMutex);
            return ownNameTag;
        }
        bool RidingAsDriver() const { return ridingDriver.load(); }
        int JavaPassengerIndex() const { return javaPassengerIndex.load(); }
        int JavaPassengerCount() const { return javaPassengerCount.load(); }
        void SetPredictedVehicle(uint64_t runtime) { predictedVehicleRuntime = runtime; }

        struct ServerMotion {
            bool poseChanged = false;
            bool teleport = false;
            bool filterTravel = false;
            bool hasVelocity = false;
            bool hasRotation = false;
            float velocity[3] = {0, 0, 0};
            float yaw = 0, pitch = 0;
            bool correction = false;
            bool stampedVelocity = false;
            uint8_t javaRelativeAxes = 0;
            bool javaAddVelocity = false;
            std::array<double, 3> javaVelocity{};
            uint64_t tick = 0;
            bool onGround = false;
            double pos[3] = {0, 0, 0};
        };
        uint64_t LastAuthTick() const { return authTick; }
        uint64_t CorrectionCount() const { return correctionsReceived.load(); }
        struct CommandResult {
            uint64_t received = 0;
            int success = 0;
            std::string output;
        };
        CommandResult LastCommandResult() const {
            std::lock_guard lock(commandResultMutex);
            return commandResult;
        }
        bool TakeServerMotion(ServerMotion& out);
        float MovementSpeedAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:movement");
            return it == ownAttributes.end() ? 0.1f : it->second;
        }
        struct EffectState {
            int id = 0;
            int amplifier = 0;
            int ticks = 0;
            bool ambient = false;
            bool particles = true;
        };
        float PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength = std::nullopt,
                                     std::span<const EffectState> effects = {});
        struct MovementAttributeState {
            bool known = false;
            std::vector<proto::PlayerAttributesEntryModifiersEntry> modifiers;
            std::array<MovementSpeedEffect, physics::bds::kEffectSpeedModifiers.size()> speedEffects{};
            std::array<float, 3> base{};
            std::array<float, 2> limits{};
            float value = 0.1f;
        };
        MovementAttributeState CaptureMovementAttribute() const {
            std::lock_guard lock(attrMutex);
            return movementState;
        }
        std::array<bool, 4> MovementAttributePresence() const {
            std::lock_guard lock(attrMutex);
            return {ownAttributes.contains("minecraft:movement"),
                    ownAttributes.contains("minecraft:underwater_movement"),
                    ownAttributes.contains("minecraft:lava_movement"),
                    ownAttributes.contains("minecraft:air_drag_modifier")};
        }
        static void ApplyMovementAttribute(MovementAttributeState& state,
                                           const proto::PlayerAttributesEntry& entry);
        static float PredictedMovementSpeed(MovementAttributeState& state, bool sprinting,
                                            std::optional<float> freezeStrength = std::nullopt,
                                            std::span<const EffectState> effects = {});
        float PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength,
                                     MovementAttributeState& snapshot,
                                     std::span<const EffectState> effects = {});
        static bool IsMovementAttribute(std::string_view name) {
            return name == "minecraft:movement" || name == "minecraft:underwater_movement" ||
                   name == "minecraft:lava_movement" || name == "minecraft:air_drag_modifier";
        }
        struct AttributeUpdate {
            uint64_t tick = 0;
            std::vector<proto::PlayerAttributesEntry> attributes;
        };
        void ApplyAttributeUpdate(const AttributeUpdate& update);
        std::vector<AttributeUpdate> TakeAttributeUpdates() {
            std::lock_guard lock(attrMutex);
            std::vector<AttributeUpdate> updates;
            updates.swap(pendingAttributeUpdates);
            return updates;
        }
        struct FreezeUpdate {
            uint64_t tick = 0;
            float strength = 0;
        };
        std::vector<FreezeUpdate> TakeFreezeUpdates() {
            std::lock_guard lock(attrMutex);
            std::vector<FreezeUpdate> updates;
            updates.swap(freezeUpdates);
            return updates;
        }
        std::optional<proto::PlayerAttributesEntry> MovementAttribute() const {
            std::lock_guard lock(attrMutex);
            return movementAttribute;
        }
        bool ServerSprinting() const {
            std::lock_guard lock(attrMutex);
            return (ownFlagWords[0] & proto::FlagsMetadataFlags1::Sprinting) != 0;
        }
        bool ServerSwimming() const {
            std::lock_guard lock(attrMutex);
            return (ownFlagWords[0] & proto::FlagsMetadataFlags1::Swimming) != 0;
        }
        std::array<float, 2> ActorSize() const {
            std::lock_guard lock(attrMutex);
            return {ownWidth * ownScale, ownHeight * ownScale};
        }
        float OwnScale() const {
            std::lock_guard lock(attrMutex);
            return ownScale;
        }
        float UnderwaterMovementSpeedAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:underwater_movement");
            return it == ownAttributes.end() ? 0.02f : it->second;
        }
        float LavaMovementSpeedAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:lava_movement");
            return it == ownAttributes.end() ? 0.02f : it->second;
        }
        std::optional<float> AirDragAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:air_drag_modifier");
            return it == ownAttributes.end() ? std::nullopt : std::optional<float>(it->second);
        }
        void ArmPredictionSync() {
            if (predictionSyncCountdown < 0)
                predictionSyncCountdown = 200;
        }
        bool SendPredictionSync();
        bool Initialized() const { return initializedSent && !spawnPlacementPending.load(); }
        void NoteBrokenSupport(int x, int y, int z, std::vector<std::pair<int, uint16_t>> above) {
            std::lock_guard lock(supportMutex);
            brokenSupports.push_back({x, y, z, std::move(above), std::chrono::steady_clock::now()});
        }
        void QueueInputFlag(uint32_t flag) {
            std::lock_guard lock(pendingInputMutex);
            pendingInputFlags.push_back(flag);
        }
        void PruneChunks(int centerChunkX, int centerChunkZ, int radiusChunks);
        bool SendLoadingScreen(bool start, std::optional<uint32_t> id = std::nullopt);
        bool SendPlayerAuthInputWithFlags(const std::vector<uint32_t>& flags, float pitchOverride,
                                          float yawOverride, uint32_t action = UINT32_MAX, int bx = 0,
                                          int by = 0, int bz = 0, int face = 1);
        bool SendChat(const std::string& message);
        // Script messages (ScriptMessagePacket): the carrier of the Perlin mod channel. The server
        // sends "perlin:<channel>" ones to client mods; the rest are the scripting API's own.
        using ScriptMessage = ModChannelQueue::Message;
        bool SendScriptMessage(const std::string& id, const std::string& data);
        std::vector<ScriptMessage> TakeScriptMessages() {
            std::lock_guard<std::mutex> lk(scriptMutex);
            return scriptMessages.Take();
        }
        std::mutex scriptMutex;
        ModChannelQueue scriptMessages; // received, not yet taken by the mod host
        float TransportPingMs() const { return transportPingMs.load(std::memory_order_relaxed); }
        uint64_t PacketsSent() const { return txPackets; }
        uint64_t BytesSent() const { return txBytes; }
        uint64_t BytesReceived() const { return rxBytes; }
        std::vector<std::string> ItemNameList() {
            std::lock_guard<std::mutex> lk(statusMutex);
            std::vector<std::string> out;
            out.reserve(itemNames.size());
            for (const auto& [id, name] : itemNames)
                out.push_back(name);
            return out;
        }
        uint64_t PacketsReceived() const { return diagPackets; }
        std::vector<java::RichChat> TakeChat();
        struct SoundRequest {
            enum class Kind { Named, Level, Stop, Control } kind = Kind::Named;
            enum class Control { Stop, Volume, Pitch, Fade, Seek, Pause, Resume } control = Control::Stop;
            std::string name;
            float x = 0, y = 0, z = 0;
            float volume = 1, pitch = 1;
            int32_t extra = 0;
            std::string entityType;
            bool baby = false, global = false, stopAll = false;
            std::optional<uint64_t> handle;
            uint32_t loopCount = 0;
            bool bypassListenerRangeCheck = false;
            bool serverInitiated = false;
            std::optional<float> playbackPositionSeconds;
            std::optional<uint32_t> javaSource;
            float controlValue = 0.0f, controlDuration = 0.0f;
        };
        std::vector<SoundRequest> TakeSounds();
        struct ParticleEvent {
            int event = 0;
            double x = 0, y = 0, z = 0;
            int32_t data = 0;
            std::string name;
            std::string molang;
            std::optional<java::ParticleBurst> javaBurst;
            std::optional<uint32_t> javaCriticalTarget;
        };
        std::vector<ParticleEvent> TakeParticles();
        struct PendingPlace {
            int x = 0, y = 0, z = 0;
            std::chrono::steady_clock::time_point at;
            bool active = false;
            int32_t held = 0;
            bool answered = false;
            uint64_t generation = 0;
        };
        bool SendCommand(const std::string& command);
        bool SendSettingsCommand(const std::string& command);
        bool SendSkinUpdate();
        std::string lastSentSkinName;
        uint64_t lastLocalOrbMs = 0;
        float lastOrbX = 0.0f, lastOrbY = 0.0f, lastOrbZ = 0.0f;
        uint32_t CommandsVersion() const {
            std::lock_guard<std::mutex> lk(commandMutex);
            return commandVersion;
        }
        std::vector<ui::CommandInfo> Commands() const {
            std::lock_guard<std::mutex> lk(commandMutex);
            return commands;
        }
        struct TabPlayer {
            std::string uuid, name;
            std::shared_ptr<const entity::SkinData> skin;
            int64_t uid = 0;
            int perm = -1;
            int javaGameMode = -1;
            int javaLatency = -1;
            std::optional<std::string> javaDisplayName{};
        };
        std::vector<TabPlayer> PlayerList() const {
            std::lock_guard<std::mutex> lk(tabMutex);
            return tabPlayers;
        }
        std::pair<std::string, std::string> JavaTabDecoration() const {
            std::lock_guard lock(tabMutex);
            return {javaTabHeader, javaTabFooter};
        }
        // RendererLivingEntity / RenderLiving / RenderArmorStand / Render.canRenderName of 1.8.9.
        std::optional<std::string> JavaNameTag(const entity::Entity& e, bool pointed, bool withinScoreRange,
                                               bool ridden) const;
        std::vector<TabPlayer> JavaTabPlayers() const {
            auto players = PlayerList();
            std::lock_guard lock(serverUiMutex);
            auto key = [&](const TabPlayer& p) {
                auto* team = javaTeams.Find(p.name);
                return std::tuple(p.javaGameMode == 3, team ? team->id : std::string{}, p.name);
            };
            std::ranges::stable_sort(players, [&](const auto& a, const auto& b) { return key(a) < key(b); });
            for (auto& p : players)
                if (!p.javaDisplayName)
                    p.javaDisplayName = javaTeams.Format(p.name);
            return players;
        }
        std::vector<std::string> PlayerNames() const;
        void ReloadChunks();
        bool SendLatencyReply(uint64_t timestamp);
        struct BlockCrack {
            int x, y, z, stage;
        };
        std::vector<BlockCrack> Cracks();
        void ClearCrack(int x, int y, int z);
        bool SendPlayerAction(uint32_t action, int bx, int by, int bz, int face = 1);
        void RequestRespawn();
        bool DeathPending() const {
            std::lock_guard<std::mutex> lk(deathMutex);
            return deathPending;
        }
        void ClearDeath() {
            std::lock_guard<std::mutex> lk(deathMutex);
            deathPending = false;
        }
        std::string DeathCause() const {
            std::lock_guard<std::mutex> lk(deathMutex);
            return deathCause;
        }
        void SetPose(float x, float y, float z, float yaw, float pitch);
        bool HaveBlockPos() const { return haveBlockPos; }
        bool GetWorldTime(int64_t& outDay, int& outTicksOfDay) const;
        bool GetWorldTicks(double& outTicks) const;
        void SetDayCycle(bool running);
        void SetEmbeddedPaused(bool paused);
        bool IsEmbeddedPaused() const { return embeddedPaused.load(); }
        struct WorldSettings {
            std::map<std::string, int> rules;
            int difficulty = 2;
            int worldGameMode = 0;
            bool commandsEnabled = true;
            bool known = false;
        };
        struct AdventureSettings {
            bool noPvm = false, noMvp = false, immutableWorld = false, showNameTags = true, autoJump = true;
        };
        static constexpr int kTotemScreenAnimation = 1000;
        struct ScreenAnimation {
            int effect = -1;
            std::chrono::steady_clock::time_point started;
        };
        ScreenAnimation TakeScreenAnimation() {
            std::lock_guard<std::mutex> lk(worldMutex);
            return std::exchange(screenAnimation, ScreenAnimation{});
        }
        bool TakeCreditsRequest() { return creditsRequested.exchange(false); }
        bool SendCreditsFinished();
        AdventureSettings Adventure() const {
            std::lock_guard<std::mutex> lk(worldMutex);
            return adventure;
        }
        WorldSettings World() const {
            std::lock_guard<std::mutex> lk(worldMutex);
            return world;
        }
        int OwnPermission() const {
            std::lock_guard<std::mutex> lk(tabMutex);
            const auto it = permByUid.find(uniqueId);
            return it == permByUid.end() ? -1 : it->second;
        }
        int DimensionId() const { return dimensionId; }
        void NoteModChunk(bool loaded, int x, int z) const;
        bool DimensionChanging() const { return dimAckPending.load(); }
        uint32_t HurtCount() const { return hurtCounter.load(); }
        struct HurtSource {
            bool known = false;
            float dx = 0, dz = 0;
            uint32_t serial = 0;
        };
        HurtSource LatestHurtSource() const {
            std::lock_guard lock(hurtMutex);
            return hurtSource;
        }
        float RainTarget() const { return rainTarget; }
        float ThunderTarget() const { return thunderTarget; }
        void NoteTime(int64_t totalOrTod);
        void NoteClock(int64_t time, bool paused);
        void GetBlockPos(int out[3]) const {
            out[0] = lastBlockPos[0];
            out[1] = lastBlockPos[1];
            out[2] = lastBlockPos[2];
        }
        bool GetSpawn(float out[3]) const {
            if (!pose.known)
                return false;
            out[0] = pose.x;
            out[1] = pose.y;
            out[2] = pose.z;
            return true;
        }

        void SetPacketHandler(PacketHandler h) { onPacket = std::move(h); }
        void SetDroppedPackets(std::vector<uint32_t> ids) {
            std::lock_guard<std::mutex> lk(dropMutex);
            dropped.assign(ids.begin(), ids.end());
            dropActive.store(!dropped.empty(), std::memory_order_release);
        }
        std::vector<std::pair<uint32_t, uint32_t>> PacketCounts() {
            std::lock_guard<std::mutex> lk(idCountMutex);
            std::vector<std::pair<uint32_t, uint32_t>> out;
            out.reserve(idCounts.size());
            for (const auto& [id, n] : idCounts)
                out.emplace_back(id, static_cast<uint32_t>(n));
            return out;
        }
        bool SendRaw(uint32_t id, const std::vector<uint8_t>& body) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            return Transmit(id, body, true);
        }
        void SetDroppedOutgoing(std::vector<uint32_t> ids) {
            std::lock_guard<std::mutex> lk(dropMutex);
            droppedOut.assign(ids.begin(), ids.end());
            dropOutActive.store(!droppedOut.empty(), std::memory_order_release);
        }
        void InjectIncoming(uint32_t id, const std::vector<uint8_t>& body);
        uint64_t SpawnLocalActor(const std::string& owner, const entity::LocalActor& actor);
        bool UpdateLocalActor(const std::string& owner, uint64_t id, const entity::LocalActor& actor);
        bool RemoveLocalActor(const std::string& owner, uint64_t id);
        std::vector<std::pair<uint64_t, entity::LocalActor>> LocalActors(const std::string& owner) const;
        std::optional<entity::LocalActor> FindLocalActor(const std::string& owner, uint64_t id) const;
        void SweepLocalActors(const std::set<std::string>& running);
        void ClearLocalActors();
        using RecordTap = std::function<void(int dir, uint32_t id, const std::vector<uint8_t>& body)>;
        void SetRecordTap(RecordTap t) {
            std::lock_guard<std::mutex> lk(tapMutex);
            recordTap = std::move(t);
            tapActive.store(static_cast<bool>(recordTap), std::memory_order_release);
        }
        using SentTap = std::function<void(uint32_t id, const std::vector<uint8_t>& body)>;
        void SetSentTap(SentTap t) {
            std::lock_guard<std::mutex> lk(tapMutex);
            sentTap = std::move(t);
            sentTapActive.store(static_cast<bool>(sentTap), std::memory_order_release);
        }
        void BeginReplayMode(const std::string& name, uint64_t localRuntimeId, int protocol) {
            cameraEffects.Reset();
            ResetPlayerAbilities();
            ResetPlayerAttributes();
            chargedItemUseReset = false;
            serverUsingItem = false;
            serverStoppedUsingItem = false;
            {
                std::lock_guard lock(statusMutex);
                ++itemStateRevision;
                itemSlotRevisions.fill(0);
                itemCooldownRevisions.clear();
                itemCooldowns.Clear();
                ResetContainerStateLocked();
                ForgetInventoryRequestsLocked(false);
            }
            replayMode = true;
            playerName = name;
            runtimeId = localRuntimeId;
            serverProtocol = protocol;
            shieldItemId = -1;
            net::context::SetProtocol(protocol);
            state = State::InGame;
            netLevel.EnableUndo(static_cast<size_t>(768) << 20);
        }
        void AdoptWorld(GameSession& old) {
            if (&old == this)
                return;
            old.WaitChunkWorkIdle();
            std::scoped_lock commitLock(chunkCommitMutex, old.chunkCommitMutex);
            CancelQueuedChunkWork();
            old.CancelQueuedChunkWork();
            netLevel.TakeFrom(old.netLevel);
            blockEntities.TakeFrom(old.blockEntities);
            chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
            old.chunkLoadOrder.Synchronize(old.netLevel.IngestGeneration());
            chunkChanges.clear();
            old.chunkChanges.clear();
        }
        void WaitChunkWorkIdle() {
            std::unique_lock lock(chunkMutex);
            // Replay callers need a bounded wait, but no polling or sleeps.
            chunkCompletionCv.wait_for(lock, std::chrono::seconds(2), [&] {
                return chunkIn.empty() && !chunkBusy;
            });
        }
        void ReplayEpoch(int64_t epoch) {
            if (epoch == netLevel.Epoch())
                return;
            WaitChunkWorkIdle();
            std::lock_guard commitLock(chunkCommitMutex);
            netLevel.SetEpoch(epoch);
        }
        bool ReplayCanRewind(int64_t epoch) const { return netLevel.CanRewindTo(epoch); }
        bool ReplayRewindWorld(int64_t epoch) {
            WaitChunkWorkIdle();
            std::lock_guard commitLock(chunkCommitMutex);
            bool rewound = false;
            {
                // Enqueue must not observe the new generation before obsolete
                // queued packets have been cancelled.
                std::lock_guard queueLock(chunkMutex);
                rewound = netLevel.RewindTo(epoch);
                if (rewound) {
                    chunkIn.clear();
                    chunkQueuedBytes = 0;
                    ++chunkCancellation;
                    chunkCompleted = chunkSubmitted;
                }
            }
            if (rewound) {
                chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
                chunkChanges.clear();
                chunkCompletionCv.notify_all();
            }
            return rewound;
        }
        bool IsReplay() const { return replayMode; }
        struct ReplayClientEvent {
            enum class Kind { Swing, BlockAction, Hotbar } kind = Kind::Swing;
            uint32_t action = 0;
            int x = 0, y = 0, z = 0, face = 0;
            int slot = 0;
        };
        void ReplaySelectSlot(int slot) {
            std::lock_guard lock(statusMutex);
            inventory.selected = std::clamp(slot, 0, 8);
        }
        void InjectClientPacket(uint32_t id, const std::vector<uint8_t>& body);
        void TakeReplayClientEvents(std::vector<ReplayClientEvent>& out) {
            out.insert(out.end(), replayClientEvents.begin(), replayClientEvents.end());
            replayClientEvents.clear();
        }
        bool ChunkWorkIdle() {
            std::lock_guard<std::mutex> lk(chunkMutex);
            return chunkIn.empty() && !chunkBusy;
        }
        std::string ServerAddress() const { return serverAddress; }
        std::string GameVersion() const { return gameVersion; }

        State GetState() const { return state; }
        PackDownloader::Progress PackProgress() const { return packs.GetProgress(); }
        std::string LastError() const { return lastError; }
        struct DisconnectInfo {
            bool happened = false;
            int reason = -1;
            std::string message;
            bool connectionLost = false;
            int outdated = 0;
            std::string serverVersion;
            int serverProtocol = 0;
            std::string clientVersion;
            int clientProtocol = 0;
        };
        DisconnectInfo GetDisconnectInfo() const {
            std::lock_guard<std::mutex> lk(disconnectMutex);
            return disconnectInfo;
        }
        bool RequestReconnect();
        int ServerProtocol() const { return serverProtocol; }
        bool MayFly() const { return mayFly; }
        bool Instabuild() const { return instabuild; }
        bool MayMine() const { return mayMine; }
        bool TakeChargedItemUseReset() { return chargedItemUseReset.exchange(false); }
        bool TakeServerStoppedUsingItem() { return serverStoppedUsingItem.exchange(false); }
        bool IsFlying() const { return isFlying; }
        uint32_t AbilitiesSeq() const { return abilitiesSeq; }
        void ApplyGameTypeAbilities(int worldGameType) {
            const int mode = gameType.load();
            const int type = mode == 5 ? worldGameType : mode;
            if (type == 1) {
                mayFly = true;
                instabuild = true;
                noClip = false;
            } else if (type == 0 || type == 2) {
                mayFly = false;
                instabuild = false;
                isFlying = false;
                noClip = false;
            }
        }
        bool Invisible() const {
            std::lock_guard lock(attrMutex);
            return (ownFlagWords[0] & (1ull << 5)) != 0;
        }
        bool Sleeping() const {
            std::lock_guard lock(attrMutex);
            return (ownFlagWords[1] & proto::FlagsMetadataFlags2::Sleeping) != 0 || (ownPlayerFlags & 2) != 0;
        }
        bool SendStopSleeping();
        bool ServerGliding() const {
            std::lock_guard<std::mutex> lk(attrMutex);
            return ((ownFlagWords[0] >> 32) & 1ull) != 0;
        }
        bool PushTowardsClosestSpace() const {
            std::lock_guard<std::mutex> lk(attrMutex);
            return (ownFlagWords[1] & proto::FlagsMetadataFlags2::PushTowardsClosestSpace) != 0;
        }
        std::array<uint64_t, 2> OwnActorFlags() const {
            std::lock_guard lock(attrMutex);
            auto flags = ownFlagWords;
            if (!ownFlagWordsKnown[0])
                flags[0] |= proto::FlagsMetadataFlags1::AffectedByGravity;
            return flags;
        }
        // Protocol 5 is "default", not Survival. Resolve it once here for all
        // UI, inventory, player physics and mod consumers of the local mode.
        int GameType() const {
            const int mode = gameType.load();
            if (mode != 5)
                return mode;
            std::lock_guard<std::mutex> lk(worldMutex);
            return world.worldGameMode == 5 ? 0 : world.worldGameMode;
        }
        bool Spectator() const {
            const int mode = GameType();
            return mode == 6 || mode == 3 || mode == 4 || noClip;
        }
        bool NoClip() const { return noClip || GameType() == 6; }
        float FlySpeed() const { return flySpeed; }
        float VFlySpeed() const { return vFlySpeed; }
        float WalkSpeed() const { return walkSpeed; }
        uint64_t CurrentServerTick() const { return serverTick; }
        bool HaveStartPos() const { return haveStartPos; }
        void GetStartPos(float out[3]) const {
            out[0] = startPos[0];
            out[1] = startPos[1];
            out[2] = startPos[2];
        }
        bool ColumnSettled(int cx, int cz) const;
        bool HaveWorldSpawn() const { return haveWorldSpawn; }
        void GetWorldSpawn(int out[3]) const {
            out[0] = worldSpawn[0];
            out[1] = worldSpawn[1];
            out[2] = worldSpawn[2];
        }

        struct ItemStackInfo {
            std::string name;
            int count = 0;
            int aux = 0;
            int damage = 0;
            uint32_t blockRuntimeId = 0;
            bool enchanted = false;
            std::string customName;
            std::string chargedItemName;
            int chargedItemCount = 0;
            bool hasColor = false;
            int32_t color = 0;
            int nbtTags = 0;
            std::vector<std::pair<int, int>> enchants;
            std::vector<std::string> lore;

            std::vector<std::string> canDestroy;
            int networkId = 0;
            bool Empty() const { return name.empty() || count <= 0; }
        };
        struct Vitals {
            float health = 20.0f, maxHealth = 20.0f, absorption = 0.0f;
            float hunger = 20.0f, saturation = 5.0f;
            int level = 0;
            float xpProgress = 0.0f;
            int air = 300, maxAir = 300;
            bool poison = false, wither = false, regeneration = false, hungerEffect = false;
            bool onFire = false;
            bool known = false;
        };
        struct InventoryView {
            ItemStackInfo hotbar[9];
            ItemStackInfo main[27];
            ItemStackInfo offhand;
            ItemStackInfo armor[4];
            ItemStackInfo craft[4];
            ItemStackInfo work[9];
            ItemStackInfo output;
            ItemStackInfo cursor;
            int selected = 0;
            ItemStackInfo horse[17];
            bool horseOpen = false;
            int horseChestSlots = 0;
            int64_t horseEntity = 0;
            ItemStackInfo chest[54];
            bool chestOpen = false;
            int chestSlots = 0;
            std::string chestTitle;

            bool chestFitRows = false;
            int furnaceKind = -1;
        };
        struct FurnaceProgress {
            float cook = 0, burn = 0;
        };
        FurnaceProgress Furnace() const;
        static constexpr int kInvArmor0 = inventory::kArmor0, kInvOffhand = inventory::kOffhand,
                             kInvCraft0 = inventory::kCraft0, kInvOutput = inventory::kOutput,
                             kInvCursor = inventory::kCursor, kInvWork0 = inventory::kWork0,
                             kInvSlots = inventory::kPlayerSlots, kInvHorse0 = inventory::kHorse0,
                             kInvHorseCount = inventory::kHorseCount, kInvChest0 = inventory::kChest0,
                             kInvChestCount = inventory::kChestCount, kInvTotal = inventory::kTotal;
        static bool IsCraftAddr(int a) {
            return (a >= kInvCraft0 && a < kInvOutput) || (a >= kInvWork0 && a < kInvSlots);
        }
        struct CreativeGroup {
            int category = 0;
            std::string name;
            ItemStackInfo icon;
        };
        struct CreativeItem {
            uint32_t entryId = 0;
            ItemStackInfo info;
            int group = 0;
        };
        struct CreativeCatalog {
            std::vector<CreativeGroup> groups;
            std::vector<CreativeItem> items;
            uint32_t version = 0;
        };
        CreativeCatalog Creative() const;
        uint32_t CreativeVersion() const;
        void InvCreativeTake(uint32_t entryId, int mode);
        void InvDestroyCursor();
        void InvClick(int addr, bool right);
        void InvShiftClick(int addr);
        void InvHotbarKey(int addr, int hotbar);
        void InvSwapOffhand(int addr);
        void SwapOffhand();
        std::atomic<bool> useOffhand{false};
        std::atomic<bool> previewOffhand{false};
        std::atomic<bool> attackOffhand{false};
        void InvDropCursor(bool whole);
        void InvDropSlot(int addr, bool whole);
        void InvReturnCursor();
        void InvPump();
        bool InvBusy() const;
        using TitleText = TitleTextState;
        Vitals GetVitals() const;

        struct LocatorWaypoint {
            std::array<uint8_t, 16> id{};
            bool visible = true;
            bool hasPosition = false;
            double x = 0, y = 0, z = 0;
            int32_t dimension = 0;
            bool hasColor = false;
            int32_t color = 0;
            bool hasActor = false;
            int64_t actorId = 0;
        };
        std::vector<LocatorWaypoint> GetLocatorWaypoints() const {
            std::lock_guard lock(locatorMutex);
            return locatorWaypoints;
        }
        std::map<int64_t, std::optional<glm::vec3>> GetTrackedPlayerLocations() const {
            std::lock_guard lock(locatorMutex);
            return trackedPlayerLocations;
        }
        InventoryView GetInventory() const;
        // Java 1.8.9 screens the client drives itself (JavaScreens.cpp).
        struct JavaTradeView {
            ItemStackInfo buy, second, sell;
            bool hasSecond = false, disabled = false;
        };
        struct JavaScreenView {
            uint8_t window = 0;
            java::v763::MenuControls controls;
            int kind = 0;
            std::array<int, 10> property{};
            int xpLevel = 0;
            bool creative = false;
            std::array<bool, 3> enchantOk{};
            std::string anvilText;
            bool anvilEnabled = false, anvilFocused = false, anvilCanTake = false, anvilHasOutput = false;
            int anvilCost = 0;
            std::vector<java::BeaconButton> beacon;
            bool beaconConfirm = false;
            std::vector<JavaTradeView> trades;
            int tradeIndex = 0;
            bool horseArmor = false, horseChest = false;
        };
        JavaScreenView GetJavaScreen() const;
        void JavaMenuButton(uint8_t window, int button, std::string_view choice);
        void JavaEnchant(int option);
        void JavaAnvilFocus(bool focused);
        void JavaAnvilEdited(const std::string& text);
        void JavaBeaconButton(int id);
        void JavaBeaconConfirm();
        void JavaBeaconCancel();
        void JavaTradeStep(int delta);
        std::vector<ItemStackInfo> JavaCreativeItems(int tab);
        ItemStackInfo JavaCreativeIcon(int tab);
        void JavaCreativeOpened();
        void JavaCreativeClick(int tab, int target, int index, int button, int clickType);
        void JavaCreativeDrag(int tab, const std::vector<int>& slots, int button);
        void JavaOpenCommandBlock(int x, int y, int z);
        void JavaOpenCommandMinecart(uint64_t eid);
        void JavaSpectatorMenu();
        bool TakeJavaPackApply(std::string& path);
        void JavaPackApplied(bool loaded);
        EquipmentSnapshot<ItemStackInfo> GetEquipment() const {
            std::lock_guard lock(statusMutex);
            return CopyEquipment<ItemStackInfo>(inventory);
        }
        std::array<ItemStackInfo, 4> GetArmor() const {
            std::lock_guard lock(statusMutex);
            return CopyArmor<ItemStackInfo>(inventory);
        }
        ItemStackInfo GetArmorItem(unsigned slot) const {
            std::lock_guard lock(statusMutex);
            return slot < 4 ? inventory.armor[slot] : ItemStackInfo{};
        }
        int64_t InventoryHorseEntity() const {
            std::lock_guard lock(statusMutex);
            return inventory.horseEntity;
        }
        int WaterWalkSpeedEnchant() const;
        int SoulSpeedEnchant() const;
        int SwiftSneakEnchant() const;
        TitleText GetTitleText() const;
        bool SelectHotbarSlot(int slot);
        bool SendSwingArm(const char* source = "build");

        bool PredictPlace(int x, int y, int z, int32_t heldRuntimeId);
        bool PredictBridgePlace(int x, int y, int z, int32_t heldRuntimeId, int face, const float click[3]);
        bool SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3], const float eye[3],
                                int use, const int dest[3], bool repeat = false);
        bool SendUseItemInAir(const float eye[3], bool held);
        void TickItemCooldowns();
        int32_t ItemCooldownTicks(std::string_view itemName) const;
        bool ItemUseOnCooldown(std::string_view itemName) const;
        bool HeldItemUseOnCooldown() const;
        bool HeldItemIsChargedCrossbow() const;
        // Item startup gates only. The caller supplies its water/rain state and
        // keeps attempted transactions independent from local use prediction.
        bool CanStartUsingHeldItem(bool inWaterOrRain) const;
        int HeldItemEnchantLevel(int id) const;
        void SetUseOffhand(bool v) { useOffhand = v; }
        bool UsingOffhand() const { return useOffhand.load(); }
        void SetAttackOffhand(bool v) { attackOffhand = v; }
        bool SendReleaseItem(const float eye[3]);
        bool SendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool SendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool SendLeaveVehicle();
        int64_t RidingUid() const { return ridingUid.load(); }
        int64_t SelfUid() const { return uniqueId; }
        bool SendPickBlock(int bx, int by, int bz);
        bool SendPickEntity(uint64_t runtimeId);
        bool SendDropSelected(int count);
        bool OpenInventory();
        bool OpenMountInventory();
        bool CloseInventory();
        bool SwapInventorySlots(int a, int b);
        bool DropInventorySlot(int slot, bool whole);
        std::vector<EffectState> GetEffects() const;
        struct EffectUpdate {
            uint64_t tick = 0;
            int id = 0, amplifier = 0;
            bool active = false;
            int32_t duration = 0;
            bool ambient = false;
            bool particles = true;
        };
        std::vector<EffectUpdate> TakeEffectUpdates();
        struct MotionUpdate {
            uint64_t tick = 0;
            std::array<double, 3> velocity{};
        };
        struct ServerMovementEffect {
            uint32_t type = 0;
            int32_t duration = 0;
            uint64_t tick = 0;
        };
        std::vector<ServerMovementEffect> TakeMovementEffects();
        bool WorkbenchOpen() const {
            std::lock_guard lock(statusMutex);
            return workbenchOpen;
        }
        bool TakeWorkbenchOpened();
        bool TakeHorseOpened();
        bool TakeChestOpened();
        bool ChestOpen() const {
            std::lock_guard lock(statusMutex);
            return inventory.chestOpen || inventory.furnaceKind >= 0;
        }
        bool HorseOpen() const {
            std::lock_guard lock(statusMutex);
            return inventory.horseOpen;
        }
        struct RecipeEntry {
            int index = 0;
            bool craftable = false;
            ItemStackInfo out;
        };
        std::vector<RecipeEntry> GetRecipes(int side) const;
        std::vector<ItemStackInfo> JavaRecipePreview(size_t cycle);
        void JavaSetRecipeBookOpen(bool open);
        void InvFillRecipe(int index);
        void InvSpread(const std::vector<int>& slots, int mode);
        void InvCreativeClone(int addr);
        void InvCreativePlace(int addr);
        uint32_t CreativeEntryFor(const ItemStackInfo& info) const;
        bool InventoryIsOpen() const {
            std::lock_guard lock(statusMutex);
            return inventoryOpen;
        }
        bool TakeServerClosedInventory();

        struct SignEditRequest {
            int x = 0, y = 0, z = 0;
            bool front = true;
        };
        struct MapView {
            int width = 128, height = 128;
            std::vector<uint32_t> pixels;
            bool locked = false;
            uint64_t revision = 0;
            std::vector<java::MapIcon> javaIcons;
            uint8_t javaScale = 0;
        };
        struct NpcDialogueView {
            uint64_t entityId = 0;
            std::string dialogue, screenName, npcName, actionJson;
            bool open = true;
        };
        struct TradeView {
            int windowId = 0;
            std::string title;
            std::vector<uint8_t> offers;
            int64_t villagerUid = 0;
            bool newUi = false;
        };
        CameraEffects& Camera() { return cameraEffects; }
        bool TakeSignRequest(SignEditRequest& out);
        bool SendSignText(int x, int y, int z, bool front, const std::string& text);
        int WindowProperty(int window, int property, int fallback) const;
        bool TakeNpcDialogue(NpcDialogueView& out);
        bool TakeTrade(TradeView& out);
        std::optional<MapView> Map(int64_t id) const;
        java::BorderBounds JavaBorder() const {
            std::lock_guard lock(worldExtraMutex);
            return javaBorder.Bounds(java::WorldBorder::Clock::now());
        }
        std::map<std::string, int32_t> JavaStatistics() const {
            std::lock_guard lock(worldExtraMutex);
            return javaStatistics;
        }
        std::string JavaServerBrand() const {
            std::lock_guard lock(worldExtraMutex);
            return javaPlugins.brand;
        }
        uint64_t JavaCameraEntity() const { return javaCameraEntity.load(); }
        bool RequestJavaCompletion(const std::string& text);
        std::optional<std::pair<std::string, std::vector<std::string>>> TakeJavaCompletion();
        bool RequestJavaStatistics();
        std::shared_ptr<const java::v763::AdvancementTree> JavaAdvancementTree();
        void SetJavaAdvancementsOpen(bool open, const std::string& tab = {});
        Level& NetLevel() { return netLevel; }
        BlockEntityStore& BlockEntities() { return blockEntities; }
        const BlockEntityStore& BlockEntities() const { return blockEntities; }
        bool HasSpawn() const { return gotSpawn; }
        int ChunksReceived() const { return chunksReceived; }
        void PumpRequests(int budget);
        int PendingSubChunkRequests() const;

        static const char* PacketName(uint32_t id);

    private:
        struct ChunkLoadContext;
        bool PredictPlaceState(int x, int y, int z, int32_t runtimeId, bool resolved);
        void HandleBatch(PreparedBatch batch);
        bool NextBatch(PreparedBatch& batch);
        void StartBatchPipeline();
        void StopBatchPipeline();
        void OnGamePacket(uint32_t id, const std::vector<uint8_t>& body, bool injected = false);
        void RegisterPacketHandlers();
        void RegisterSessionHandlers();
        void RegisterWorldStateHandlers();
        void RegisterLevelHandlers();
        void RegisterLocalPlayerHandlers();
        void RegisterEntityLifecycleHandlers();
        void RegisterEntityStateHandlers();
        void RegisterPlayerRuleHandlers();
        void ParseBlockEntities(const uint8_t* data, size_t size, bool scan,
                                const ChunkLoadContext* context = nullptr);
        BlockEntityStore blockEntities;
        void RegisterServerUiHandlers();
        void RegisterWorldExtraHandlers();
        void RegisterProtocolExtras();
        void RegisterIgnoredHandlers();
        struct PropertyDef {
            std::string name;
            int type = 0;
            std::vector<std::string> values;
        };
        void ParsePropertySchema(const std::vector<uint8_t>& nbt);
        void ApplyEntityProperties(uint64_t rid, const std::string& type,
                                   const proto::EntityProperties& props);
        mutable std::mutex propertyMutex;
        std::unordered_map<std::string, std::vector<PropertyDef>> propertySchemas;
        CameraEffects cameraEffects;
        mutable std::mutex worldExtraMutex;
        std::deque<SignEditRequest> signRequests;
        std::map<uint32_t, SignEditRequest> signForms;
        uint32_t signFormSerial = 0;
        std::map<int, std::map<int, int>> windowData;
        std::map<int64_t, MapView> maps;
        std::deque<NpcDialogueView> npcDialogues;
        std::optional<TradeView> pendingTrade;
        std::atomic<uint64_t> syntheticEntityId{0x7000000000ull};
        std::atomic<int> gameCreditsStatus{0};
        std::atomic<int> controlsScheme{0};
        mutable std::mutex serverUiMutex;
        std::deque<ServerForm> pendingForms;
        struct OpenBookState {
            book::Document original;
            java::BookState javaBook;
            int slot = 0;
            uint64_t world = 0, revision = 0, epoch = 0;
            bool pending = true;
        };
        std::optional<OpenBookState> openBook;
        uint64_t bookSerial = 0;

        ui::DduiState dduiState;
        std::deque<ui::DduiScreen> pendingDdui;
        std::set<uint32_t> openDdui;
        std::atomic<bool> formClosed{false};
        std::vector<BossBar> bossBars;
        struct Objective {
            std::string name, display;
            int sortOrder = 0;
        };
        std::map<std::string, Objective> objectives;
        std::string sidebarObjective;
        struct ScoreKey {
            std::string objective;
            int64_t id = 0;
            bool operator<(const ScoreKey& o) const {
                return objective != o.objective ? objective < o.objective : id < o.id;
            }
        };
        struct ScoreValue {
            std::string name;
            int32_t score = 0;
            int64_t entity = 0;
        };
        std::map<ScoreKey, ScoreValue> scoreValues;
        SnapshotCache<ScoreboardView> scoreboardCache;
        std::map<int64_t, int64_t> scoreIdentities;
        std::deque<ServerToast> toasts;
        GuiDataState guiData;
        InventoryUiOptions inventoryUiOptions;
        std::array<FurnaceUiOptions, 3> furnaceUiOptions{};
        std::atomic<uint32_t> inputLocks{0};
        std::atomic<bool> immobile{false};
        std::atomic<bool> legacyInventory{false};
        std::vector<proto::ItemV4> legacyDrops;
        std::atomic<uint32_t> hiddenHud{0};
        net::PacketDispatcher dispatcher;
        bool SendRequestNetworkSettings();
        bool SendLogin();
        bool SendResourcePackResponse(proto::ResourcePackClientResponsePacketResponseStatus status);
        bool SendRequestChunkRadius();
        bool SendClientCacheStatus();
        bool SendSetLocalPlayerAsInitialized();
        void ResetMovementProtocolState();
        void QueueTeleportAcknowledgment();
        void FinishLoadingIfReady();

        bool Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable);
        struct DeferredChunkChanges {
            struct CellEdit {
                uint64_t revision = 0;
                uint16_t value = 0;
            };
            struct Section {
                std::unordered_map<uint16_t, CellEdit> cells;
                std::unordered_map<uint16_t, uint64_t> blockEntities;
            };
            Level::ChunkWriteTarget target;
            std::unordered_map<int, Section> sections;
        };
        struct ChunkLoadContext {
            ChunkLoadOrder::Ticket order;
            Level::ChunkWriteTarget target;
            std::shared_ptr<DeferredChunkChanges> changes;
        };
        void HandleLevelChunk(const proto::LevelChunkPacket& packet,
                              std::optional<ChunkLoadContext> resumed = std::nullopt);
        void HandleSubChunk(const proto::SubchunkPacket& packet);
        void QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count, bool distant = false);
        void UpdateColumnLod();
        void FillUnstreamedColumns();
        bool clientGen = false;
        bool flatWorld = false;
        std::atomic<uint64_t> worldSerial{0};
        bool hardcore = false;
        int maxViewDistance = 32;
        std::atomic<int> grantedRadius{0};
        std::atomic<int64_t> lastColumnMs{0};
        std::chrono::steady_clock::time_point lastFill;
        uint64_t statFilled = 0;
        struct PreparedSubChunk {
            int absY = 0;
            Chunk::PreparedSection storage;
        };
        bool PrepareSubChunk(int cx, int cz, int absSubY, const SubChunkData& sc, PreparedSubChunk& prepared);
        bool ChunkContextCurrent(const ChunkLoadContext& context, bool requireSlot) const;
        bool ChunkInputCurrent() const;
        void RecordChunkCellUpdate(int x, int y, int z, unsigned layer, uint16_t value);
        void RecordChunkBlockEntityUpdate(int x, int y, int z);
        std::shared_ptr<DeferredChunkChanges> ActiveChunkChanges(int x, int y, int z);
        void ApplyPendingChunkChanges(const ChunkLoadContext& context, PreparedSubChunk& prepared) const;
        bool HasNewerChunkBlockEntity(const ChunkLoadContext& context, int x, int y, int z) const;
        void ApplyBiomeColumn(int cx, int cz, const std::vector<uint8_t>& payload);

        void ChunkWorkerMain();
        void StartChunkWorker();
        void StopChunkWorker();
        enum class ChunkBarrierResult { Ready, Cancelled, Reentrant };
        ChunkBarrierResult WaitForEarlierChunkWork(uint64_t generation);
        void CancelQueuedChunkWork();
        bool ChunkReceiveBackpressured();
        void QueueChunkPacket(uint32_t id, const std::vector<uint8_t>& body,
                              const net::context::Settings& codec);
        std::thread chunkThread;
        std::unique_ptr<ThreadPool> decodePool;
        std::mutex chunkMutex;
        // Reset and final chunk/request/block-entity publication share this lock;
        // decoding and storage preparation never hold it.
        mutable std::mutex chunkCommitMutex;
        ChunkLoadOrder chunkLoadOrder;
        std::unordered_map<ChunkPos, std::weak_ptr<DeferredChunkChanges>, ChunkPosHash> chunkChanges;
        std::condition_variable chunkCv;
        std::condition_variable chunkCompletionCv;
        struct ChunkPacket {
            uint32_t id;
            std::vector<uint8_t> body;
            net::context::Settings codec;
            uint64_t generation = 0;
            uint64_t sequence = 0;
            uint64_t cancellation = 0;
        };
        std::deque<ChunkPacket> chunkIn;
        size_t chunkQueuedBytes = 0, chunkActiveBytes = 0, chunkActiveCount = 0;
        bool chunkStop = false;
        bool chunkBusy = false;
        uint64_t chunkSubmitted = 0, chunkCompleted = 0, chunkCancellation = 0;
        uint32_t chunkBarrierWaiters = 0;
        std::thread::id chunkWorkerId;

        bool ConnectWithRetry(const std::string& host, uint16_t port, bool transfer);
        bool ConnectImpl(const std::string& host, uint16_t port, const nethernet::JoinPreference& preference);
        bool FinishAuthentication();
        session::OutdatedSide loginRejection = session::OutdatedSide::None;
        void BeginTransfer();
        void ResetForTransfer();
        PackDownloader packs;
        std::future<std::pair<bool, std::string>> authTask;
        size_t packsExpected = 0;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> transferring{false};
        std::atomic<bool> transferRequested{false};
        std::thread transferThread;
        bool IsTransferWorker() const;
        void UpdateBedrock();
        std::mutex updateMutex;
        std::string transferHost;
        uint16_t transferPort = 0;
        std::string lastHost;
        uint16_t lastPort = 0;
        mutable std::mutex disconnectMutex;
        DisconnectInfo disconnectInfo;
        void SetDisconnectInfo(int reason, const std::string& message, bool lost);
        void SetOutdated(int who);

        bedrock::Session bedrockSession;
        std::unique_ptr<java::session::Session> javaSession;
        java::Connection* JavaTransport() const { return javaSession ? javaSession->Transport() : nullptr; }
        bool javaModern = false;
        std::string javaProfileId;
        java::v763::Dimensions javaDimensions;
        java::v763::ChatTypes javaChatTypes;
        std::unordered_map<std::string, uint8_t> javaLocalBiomes;
        std::vector<uint8_t> javaBiomeIds;
        java::v763::Dimension javaDimension;
        std::string javaWorldKey;
        std::unordered_map<uint32_t, std::pair<uint16_t, uint16_t>> javaModernBlocks;
        java::v763::BlockPredictions javaPredictions;
        movement::MoveInput::JavaCollisionPose javaCollisionPose;
        void ApplyJavaBlockCorrection(const java::v763::BlockCorrection& correction);
        std::mutex javaChatMutex;
        java::v763::ChatHistory javaChatHistory;
        java::v763::ChatSigner javaChatSigner;
        java::v763::PlayState javaPlay;
        std::shared_ptr<const java::v763::AdvancementTree> javaAdvancementTree;
        java::v763::TrimRegistry javaTrims;
        std::unordered_map<uint32_t, std::vector<uint32_t>> javaPassengers;
        float javaEyeHeight = 1.62f;
        std::vector<ItemStackInfo> javaRecipeOutputs;
        bool DecodeJavaPlayState(uint32_t id, java::Reader& in);
        bool DecodeJavaWorldEvent(uint32_t id, java::Reader& in);
        bool Java1201Biomes(java::Reader& in);
        void ApplyJavaBiomes(int x, int z, int y, const std::array<uint16_t, 64>& samples);
        std::vector<RecipeEntry> JavaRecipes(int side) const;
        void JavaFillRecipe(int index);
        struct JavaChatPeer {
            java::v763::Uuid session{};
            java::Bytes publicKey;
            int64_t expires = 0;
            int64_t lastIndex = -1;
        };
        std::map<java::v763::Uuid, JavaChatPeer> javaChatPeers;
        bool javaSecureChat = false;
        uint32_t javaSequence = 0;
        java::v763::AttackCooldown javaAttack1201;
        uint32_t javaMenuState = 0, javaPlayerState = 0;
        bool ReadJavaPlayerChat(java::Reader& in);
        bool DecodeJava1201(uint32_t id, java::Reader& in);
        bool Java1201World(java::Reader& in, bool respawn);
        bool Java1201Column(java::Reader& in, bool full);
        std::pair<uint16_t, uint16_t> Java1201Block(uint32_t state);
        bool SendJava1201(uint32_t id, const java::Writer& packet);
        bool javaLocalAppearance = false;
        java::Connection::Authorize javaAuthorize;
        std::array<uint16_t, 4096> javaBlocks{};
        std::array<bool, 4096> javaBlocksKnown{};
        java::Inventory javaInventory;
        java::AnvilName javaAnvil;
        std::vector<java::Trade> javaTrades;
        int javaTradeIndex = 0, javaTradeUsed = -1;
        std::array<java::Slot, 2> javaWindowSeen{};
        bool javaBeaconBuilt = false;
        std::array<java::Slot, 46> javaCreativeSnapshot{};
        // Protected by worldExtraMutex / serverUiMutex / statusMutex respectively.
        std::set<uint32_t> javaRecipes1122, javaHighlightedRecipes1122;
        java::v1122::AdvancementState javaAdvancements1122;
        std::string javaAdvancementTab1122;
        bool javaRecipeBookOpen1122 = false, javaRecipeBookFilter1122 = false;
        std::optional<std::pair<int, uint32_t>> javaLastRecipe1122;
        std::map<std::string, int64_t> javaBossIds;
        int64_t javaBossSerial = 0;
        std::map<int, int> javaCooldowns1122;
        std::pair<int, int> javaCreativeDrag{0, 0};
        std::vector<int> javaCreativeDragSlots;
        std::map<uint64_t, std::pair<std::string, std::string>> javaCommandMinecarts;
        struct JavaLocalForm {
            enum class Kind {
                Command,
                SpectatorRoot,
                SpectatorPlayers,
                SpectatorTeams,
                PackPrompt
            } kind = Kind::Command;
            std::vector<std::string> actions;
            java::CommandBlockEdit command;
            bool required = false;
            uint64_t packSerial = 0;
        };
        std::map<uint32_t, JavaLocalForm> javaForms;
        uint32_t javaFormSerial = 0;
        struct JavaPackJob {
            std::string path, hash;
            bool valid = true;
            std::atomic<bool> done{false}, taken{false}, cancel{false};
        };
        std::atomic<uint64_t> javaPackSerial{0};
        std::mutex javaPackMutex;
        std::shared_ptr<JavaPackJob> javaPackJob;
        void JavaWindowOpenedLocked();
        void JavaWindowChangedLocked(bool serverResult = false);
        void SendJavaAnvilNameLocked();
        std::string JavaDisplayName(const java::Slot& s) const;
        std::string JavaItemViewName(const java::Slot& s) const;
        bool JavaCustomPayload(const std::string& channel, java::Reader& in);
        const std::vector<java::Slot>& JavaCreativeStacks(int tab);
        std::array<std::vector<java::Slot>, 12> javaCreativeTabs;
        void JavaCreativeSyncLocked();
        bool SendJavaCreativeSlotRaw(int slot, const java::Slot& item);
        void JavaCreativeDropLocked(const java::Slot& stack);
        uint32_t PushJavaFormLocked(JavaLocalForm form, const std::string& json);
        void JavaShowCommandBlock(java::CommandBlockEdit edit);
        void JavaSpectatorPlayers(const std::vector<std::string>& names);
        void JavaSpectatorTeams();
        void JavaResourcePack(const std::string& url, const std::string& hash, bool required = false,
                              const std::string& prompt = {});
        void JavaPackStatus(const std::string& hash, java::v763::PackStatus status);
        void JavaCancelPack();
        static void JavaDownload1201Pack(std::shared_ptr<JavaPackJob> job, std::string url,
                                         std::string username, std::string uuid);
        void JavaDownloadPack(const std::string& url, const std::string& hash);
        bool JavaLocalFormResponse(uint32_t id, const std::string* data);
        std::array<std::optional<java::Slot>, 110> javaSlotViewCache;
        ItemStackInfo JavaItemView(const java::Slot& item);
        void SyncJavaInventoryLocked();
        bool JavaClick(int addr, int button, int mode);
        bool JavaClickLocked(int slot, int button, int mode);
        int JavaWireSlotLocked(int addr) const;
        void ResetJavaWindowLocked();
        bool OpenJavaInventory();
        bool CloseJavaInventory();
        void JavaInventoryPump();
        bool JavaWindowPacket(uint32_t id, java::Reader& in);
        struct JavaClickRequest {
            int slot, button, mode;
        };
        std::deque<JavaClickRequest> javaClicks;
        std::deque<uint16_t> javaPendingClicks;
        std::chrono::steady_clock::time_point javaClickAt{};
        int javaLastClickAddr = -1;
        std::chrono::steady_clock::time_point javaLastClickAt{};
        bool javaAwaitWindowSync = false, javaAwaitCursorSync = false;
        bool javaCloseWanted = false;
        bool javaServerClosed = false;
        bool javaJoined = false, javaSkyLight = true;
        int javaWireDimension = 0;
        java::WorldBorder javaBorder;
        java::PluginState javaPlugins;
        java::CombatEvent javaCombat;
        std::map<std::string, int32_t> javaStatistics;
        std::atomic<uint64_t> javaCameraEntity{0};
        std::map<uint64_t, std::chrono::steady_clock::time_point> javaLightning;
        uint32_t javaCompletionId = 0;
        // Firework attachment metadata, guarded by worldExtraMutex.
        std::set<uint64_t> javaAttachedRockets;
        std::optional<std::string> javaCompletionPending;
        std::optional<std::pair<std::string, std::vector<std::string>>> javaCompletion;
        void ResetJavaPlayExtras(bool newConnection);
        void SetJavaSleeping(uint64_t id, bool asleep);
        std::array<double, 3> javaPosition{};
        bool javaSentSprint = false, javaSentSneak = false;
        int javaSentHeldSlot = 0;
        int javaSentViewDistance = -1;
        bool javaInvulnerable = false;
        std::atomic<int> javaSprintState{-1};
        java::MovementAttribute javaMovementAttribute;
        java::v1122::AttackCooldown javaAttackCooldown;
        std::optional<std::array<int, 3>> javaLookBlock;
        void JavaSendClientSettings();
        void JavaApplyGameType(int type);
        bool ConnectJava(const std::string& host, uint16_t port);
        void UpdateJava();
        void ApplyJavaMetadata(uint64_t eid, const std::vector<java::Metadata>& metadata);
        std::optional<java::Textures> javaOwnTextures;
        struct JavaSkinRequest {
            std::string uuid;
            java::Textures textures;
        };
        struct JavaSkinJob {
            JavaSkinRequest request;
            std::future<std::shared_ptr<const entity::SkinData>> result;
        };
        std::deque<JavaSkinRequest> javaSkinQueue;
        std::vector<JavaSkinJob> javaSkinJobs;
        std::map<std::string, java::Textures> javaSkinRequests;
        std::map<std::string, std::shared_ptr<const entity::SkinData>> javaSkinCache;
        void QueueJavaSkin(const std::string& uuid, const java::Textures& textures);
        void PublishJavaSkin(const std::string& uuid, const std::shared_ptr<const entity::SkinData>& skin);
        void PumpJavaSkins();
        std::map<std::string, int64_t> javaScoreIds;
        java::TeamBook javaTeams;
        std::chrono::steady_clock::time_point javaTeamWarningAt{};
        std::array<std::string, 19> javaDisplayObjectives{};
        bool HandleJavaPacket(uint32_t id, java::Reader& packet);
        bool JoinJavaWorld(uint32_t eid, uint8_t mode, int dim, int difficulty, bool flat);
        bool RespawnJavaWorld(uint8_t mode, int dim, int difficulty, bool flat, bool dimensionChanged);
        bool DecodeJavaPacket(uint32_t id, java::Reader& packet);
        bool DecodeJavaPlayerPacket(uint32_t id, java::Reader& in);
        bool DecodeJavaEntitiesPacket(uint32_t id, java::Reader& in);
        bool DecodeJavaWorldPacket(uint32_t id, java::Reader& in);
        bool DecodeJavaInterfacePacket(uint32_t id, java::Reader& in);
        bool DecodeJava1122Packet(uint32_t id, java::Reader& packet);
        bool JavaColumn(java::Reader& in, int x, int z, uint16_t mask, bool sky, bool full,
                        const java::v1122::Column* modern = nullptr);
        bool JavaColumn1122(java::Reader& in);
        bool ReadJavaEntityMetadata(java::Reader& in, uint64_t eid, std::string_view type, bool player,
                                    bool living, std::vector<java::Metadata>& out);
        uint16_t JavaBlock(uint16_t state);
        std::map<std::array<uint16_t, 7>, uint16_t> javaAppearanceCache;
        void RefreshJavaAppearance(int x, int y, int z, JavaBlockSnapshotReader& reader);
        void RefreshJavaColumnBorder(int x, int z);
        void SetJavaWorldBlock(int x, int y, int z, uint16_t state);
        void QueueSignEditor(int x, int y, int z, bool front);
        LatencySamples receiveLatency, codecLatency, dispatchLatency, transmitLatency;
        std::atomic<float> transportPingMs{-1.0f};
        std::chrono::steady_clock::time_point nextTransportSample{};
        SignalingRoute signalingRoute;
        std::unique_ptr<ClientIdentity> identity;
        std::atomic<State> state{State::Disconnected};
        std::string lastError;
        PacketHandler onPacket;
        RecordTap recordTap;
        SentTap sentTap;
        std::atomic<bool> sentTapActive{false};
        std::mutex tapMutex;
        std::atomic<bool> tapActive{false};
        bool replayMode = false;
        net::PacketDispatcher replayClientDispatcher;
        bool replayClientReady = false;
        std::vector<ReplayClientEvent> replayClientEvents;
        std::mutex dropMutex;
        std::vector<uint32_t> dropped;
        std::atomic<bool> dropActive{false};
        std::vector<uint32_t> droppedOut;
        std::atomic<bool> dropOutActive{false};

        Level netLevel;
        std::atomic<bool> blockNamesLearned{false};
        std::atomic<bool> itemUseOnActive{false};
        int itemUseDest[3] = {0, 0, 0};
        std::atomic<bool> haveLoggedInteraction{false};
        mutable std::mutex placeMutex;
        PendingPlace pendingPlace;
        void ConfirmPlace(int x, int y, int z, int32_t runtimeId);
        struct PredictedPlace {
            int x = 0, y = 0, z = 0;
            uint16_t id = 0, previous = 0;
            std::chrono::steady_clock::time_point at;
            uint64_t generation = 0;
        };
        std::mutex predictMutex;
        std::vector<PredictedPlace> predictedPlaces;
        void ExpirePredictions();
        void NoteUnknownBlock(int32_t networkId);
        std::atomic<bool> gotSpawn{false};
        std::atomic<int> chunksReceived{0};
        std::mutex reqMutex;
        mutable std::mutex tabMutex;
        mutable std::mutex deathMutex;
        std::string deathCause;
        bool deathPending = false;
        std::vector<TabPlayer> tabPlayers;
        std::string javaTabHeader, javaTabFooter;
        std::map<int64_t, int> permByUid;
        mutable std::mutex worldMutex;
        WorldSettings world;
        AdventureSettings adventure;
        ScreenAnimation screenAnimation;
        std::atomic<bool> creditsRequested{false};
        mutable std::mutex commandMutex;
        std::vector<ui::CommandInfo> commands;
        uint32_t commandVersion = 0;
        struct CrackState {
            int x = 0, y = 0, z = 0;
            double progress = 0.0;
            double perSecond = 0.0;
            std::chrono::steady_clock::time_point since;
            std::optional<uint32_t> javaBreaker;
            int javaStage = 0;
        };
        std::mutex crackMutex;
        std::vector<CrackState> crackStates;
        int lastClearedCrack[3] = {0, 0, 0};
        std::chrono::steady_clock::time_point lastClearedAt;
        std::set<std::tuple<int, int, int, int>> requestedSlots;
        class NearestQueue {
        public:
            using Key = std::tuple<int, int, int, int>;
            NearestQueue() : set(Less{this}) {}
            NearestQueue(const NearestQueue&) = delete;
            NearestQueue& operator=(const NearestQueue&) = delete;
            NearestQueue& operator=(NearestQueue&&) {
                set.clear();
                return *this;
            }
            void SetCenter(int x, int z) {
                if (x == cx && z == cz)
                    return;
                std::vector<Key> all(set.begin(), set.end());
                set.clear();
                cx = x;
                cz = z;
                set.insert(all.begin(), all.end());
            }
            void push(const Key& k) { set.insert(k); }
            bool empty() const { return set.empty(); }
            size_t size() const { return set.size(); }
            Key front() const { return *set.begin(); }
            void pop() { set.erase(set.begin()); }
            template <class Pred> void EraseIf(Pred&& pred) { std::erase_if(set, pred); }

        private:
            struct Less {
                const NearestQueue* q;
                bool operator()(const Key& a, const Key& b) const {
                    const auto d = [this](const Key& k) {
                        const long long dx = std::get<1>(k) - q->cx, dz = std::get<3>(k) - q->cz;
                        return dx * dx + dz * dz;
                    };
                    const long long da = d(a), db = d(b);
                    if (da != db)
                        return da < db;
                    return std::tie(std::get<0>(a), std::get<1>(a), std::get<3>(a), std::get<2>(a)) <
                           std::tie(std::get<0>(b), std::get<1>(b), std::get<3>(b), std::get<2>(b));
                }
            };
            int cx = 0, cz = 0;
            std::set<Key, Less> set;
        };
        NearestQueue reqQueue;
        NearestQueue reqQueueFar;
        struct ColumnInfo {
            int dim = 0, firstSubY = 0, slots = 0;
            std::vector<uint8_t> biomes;
        };
        std::unordered_map<ChunkPos, ColumnInfo, ChunkPosHash> columns;
        int nearRadius = 1 << 20;
        int lodScanCentre[2] = {INT32_MIN, INT32_MIN};
        int lodScanRadius = -1;
        std::map<std::tuple<int, int, int, int>, std::chrono::steady_clock::time_point> inflight;
        std::map<std::tuple<int, int, int, int>, int> retries;
        static constexpr int kMaxSubChunkRetries = 3;
        void ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                    bool forgetLoadOrder = true);
        void CompleteRequest(const std::tuple<int, int, int, int>& key, bool retry);
        void DropSlot(const std::tuple<int, int, int, int>& key, std::vector<std::pair<int, int>>& completed);
        void FinishColumns(const std::vector<std::pair<int, int>>& columns);
        std::map<std::pair<int, int>, int> colPending;

        struct BlobWait {
            std::vector<uint64_t> hashes;
            std::vector<std::vector<uint8_t>> parts;
            std::vector<bool> filled;
            size_t missing = 0;
            std::optional<proto::LevelChunkPacket> column;
            std::tuple<int, int, int, int> slot{};
            ChunkLoadContext context;
            std::vector<uint8_t> tail;
            std::chrono::steady_clock::time_point askedAt;
            int asks = 0;
        };
        std::mutex blobMutex;
        uint64_t nextBlobWait = 0;
        std::unordered_map<uint64_t, BlobWait> blobWaits;
        std::unordered_map<uint64_t, std::vector<uint64_t>> blobWaiters;
        std::atomic<uint64_t> statBlobHit{0}, statBlobMiss{0};
        bool LoadBlobs(BlobWait& wait, std::vector<uint64_t>& missing, std::vector<uint64_t>& have);
        void SendBlobStatus(const std::vector<uint64_t>& missing, const std::vector<uint64_t>& have);
        void HandleCachedColumn(const proto::LevelChunkPacket& packet, const ChunkLoadContext& context);
        void HandleCacheMiss(const proto::ClientCacheMissResponsePacket& packet);
        std::vector<uint8_t> JoinBlobs(BlobWait& wait);
        struct SubChunkBody {
            std::tuple<int, int, int, int> key{};
            ChunkLoadContext context;
            std::vector<uint8_t> owned;
            const std::vector<uint8_t>* borrowed = nullptr;
            bool allAir = false;
            bool hasData = true;
            bool retry = false;
            bool requireLatest = false;
            const std::vector<uint8_t>& Bytes() const { return borrowed ? *borrowed : owned; }
        };
        void DecodeSubChunkBodies(const std::vector<SubChunkBody>& bodies);
        void RetryBlobWaits();

        std::string playerName = "Perlin";
        mutable std::mutex worldNameMutex;
        std::string worldName;
        LoadedSkin skin;
        entity::EntityTracker entities;
        mutable std::mutex localActorMutex;
        struct OwnedLocalActor {
            std::string owner;
            entity::LocalActor actor;
        };
        std::map<uint64_t, OwnedLocalActor> localActors;
        void RecordLocalActor(uint64_t id, bool removed, const entity::LocalActor& actor = {});
        std::shared_ptr<xbox::Account> account;
        std::shared_ptr<friendworld::Lease> friendLease;
        xbox::Credentials onlineCreds;
        std::string accountKey;
        std::shared_ptr<EC_KEY> swapKey;
        std::string playerUuid;
        std::string serverAddress;
        std::string gameVersion;
        int protocolOverride = 0;
        std::atomic<bool> joinOlderServers{true};
        std::string versionOverride;
        PlayerPose pose;
        uint64_t runtimeId = 0;
        int64_t uniqueId = 0;
        uint64_t authTick = 0;
        uint64_t serverTick = 0;
        float lastAuthPos[3] = {0, 0, 0};
        float lastAuthHead[3] = {0, 0, 0};
        bool haveLastAuthPos = false;
        proto::Vec3F HeadPos(const float fallback[3]) const {
            if (!haveLastAuthPos)
                return {fallback[0], fallback[1], fallback[2]};
            return {lastAuthHead[0], lastAuthHead[1], lastAuthHead[2]};
        }
        bool pendingTeleportAck = false;
        uint64_t pendingTeleportSerial = 0;
        uint64_t movementInputEpoch = 0;
        std::vector<uint32_t> pendingInputFlags;
        std::mutex pendingInputMutex;
        struct BrokenSupport {
            int x, y, z;
            std::vector<std::pair<int, uint16_t>> above;
            std::chrono::steady_clock::time_point at;
        };
        std::vector<BrokenSupport> brokenSupports;
        std::mutex supportMutex;
        std::chrono::steady_clock::time_point lastSwingAt;
        std::deque<BlockActionData> pendingBlockActions;
        uint32_t blockActionGroup = 0;
        std::deque<ServerMotion> serverMotions;
        void QueueServerMotion(ServerMotion motion);
        mutable std::mutex attrMutex;
        std::map<std::string, float> ownAttributes;
        std::array<uint64_t, 2> ownFlagWords{};
        std::array<bool, 2> ownFlagWordsKnown{};
        std::optional<proto::PlayerAttributesEntry> movementAttribute;
        MovementAttributeState movementState;
        std::vector<AttributeUpdate> pendingAttributeUpdates;
        std::vector<FreezeUpdate> freezeUpdates;
        void ApplyMovementAttribute(const proto::PlayerAttributesEntry& entry);
        int64_t ownPlayerFlags = 0;
        float ownScale = 1.0f, ownWidth = 0.6f, ownHeight = 1.8f;
        int predictionSyncCountdown = -1;
        bool flying = false;
        std::atomic<bool> initializedSent{false};
        bool startGameSeen = false;
        bool spawnSeen = false;
        bool repeatSpawn = false;
        bool spawnPoseConfirmed = false;
        bool spawnPlacementNeedsPose = false;
        std::atomic<bool> spawnPlacementPending{false};
        std::chrono::steady_clock::time_point spawnAt;
        std::chrono::steady_clock::time_point startGameAt;
        std::atomic<int> viewCenterChunk[2] = {0, 0};
        int viewRadiusChunks = 0;
        uint64_t movePacketsSent = 0;
        std::atomic<uint64_t> correctionsReceived{0};
        mutable std::mutex commandResultMutex;
        CommandResult commandResult;
        uint64_t statLevelChunks = 0, statRequestsSent = 0, statSubChunkReplies = 0, statSubChunksFailed = 0;
        std::atomic<uint64_t> statSubChunksApplied{0};
        std::chrono::steady_clock::time_point lastStatLog;
        float startPos[3] = {0, 0, 0};
        bool haveStartPos = false;
        SeenChunkColumns seenColumns;
        uint64_t statResult[8] = {};
        void LogChunkStats();
        int lastBlockPos[3] = {0, 0, 0};
        bool haveBlockPos = false;
        int chunkRadius = 8;
        std::atomic<int> serverProtocol{0};
        std::atomic<int32_t> shieldItemId{-1};
        net::context::Settings PacketCodecSettings() const {
            return {serverProtocol.load(std::memory_order_relaxed),
                    shieldItemId.load(std::memory_order_relaxed)};
        }

        bool mayFly = false;
        bool noClip = false;
        bool instabuild = false;
        bool mayMine = true;
        std::atomic<bool> chargedItemUseReset{false};
        std::atomic<bool> serverUsingItem{false};
        std::atomic<bool> serverStoppedUsingItem{false};
        std::atomic<int> gameType{0};
        bool isFlying = false;
        uint32_t abilitiesSeq = 0;
        float flySpeed = 0.05f;
        float vFlySpeed = 1.0f;
        float walkSpeed = 0.1f;

        int worldSpawn[3] = {0, 0, 0};
        bool haveWorldSpawn = false;

        mutable std::mutex timeMutex;
        int64_t timeTotal = -1;
        bool clockPaused = false;
        std::atomic<bool> embeddedPaused{false}; // changes serialized by timeMutex
        uint64_t overworldClockId = 0x63d7ede73c38f916ULL;
        std::atomic<int> dimensionId{0};
        std::atomic<uint32_t> hurtCounter{0};
        float lastHealth = -1.0f;
        std::chrono::steady_clock::time_point lastHurtAt;
        void NoteHurt();
        void NoteKnockback(float vx, float vz);
        mutable std::mutex hurtMutex;
        HurtSource hurtSource;
        float knockX = 0, knockZ = 0;
        std::chrono::steady_clock::time_point knockAt;
        std::atomic<bool> dimAckPending{false};
        std::chrono::steady_clock::time_point dimAckSince;
        std::optional<uint32_t> dimLoadingId;
        void ResetWorldForDimension();
        void DropFormsForWorldChange();
        void FinishDimensionChange();
        std::atomic<float> rainTarget{0.0f};
        std::atomic<float> thunderTarget{0.0f};
        std::atomic<bool> dayCycleRunning{true};
        std::atomic<uint64_t> diagPackets{0};
        std::atomic<uint64_t> otherSubClientPackets{0};
        std::atomic<int64_t> lastPacketMs{0};
        std::string lastViolation;
        std::atomic<uint64_t> latencyRequests{0}, latencyReplies{0}, latencyReplyFailures{0};
        std::atomic<uint64_t> txPackets{0};
        std::atomic<uint64_t> txBytes{0};
        std::atomic<uint64_t> rxBytes{0};
        std::atomic<uint64_t> rxWireBytes{0};
        std::mutex idCountMutex;
        std::map<uint32_t, uint64_t> idCounts;
        std::atomic<uint32_t> diagLastId{0};
        std::chrono::steady_clock::time_point diagAt;
        uint64_t diagPrevPackets = 0;
        uint64_t diagPrevOtherSubClientPackets = 0;
        bool diagLostLogged = false;
        std::chrono::steady_clock::time_point timeAt;

        void RegisterPlayerStateHandlers();
        void RegisterInventoryHandlers();
        void RegisterContainerHandlers();
        void RegisterEquipmentHandlers();
        void RegisterHudHandlers();
        ItemStackInfo ConvertItemStack(const proto::ItemV4& raw);
        void StoreInventoryItems(proto::WindowIDVarint window,
                                 const std::optional<proto::FullContainerName>& container, int firstSlot,
                                 const std::vector<proto::ItemV4>& items, bool whole);
        void ResetPlayerState();
        void ResetPlayerAbilities();
        void ResetPlayerAttributes();
        mutable std::mutex statusMutex;
        mutable std::mutex locatorMutex;
        std::vector<LocatorWaypoint> locatorWaypoints;
        std::map<int64_t, std::optional<glm::vec3>> trackedPlayerLocations;
        Vitals vitals;
        InventoryView inventory;
        proto::ItemV4 inventoryRaw[36];
        std::atomic<int64_t> ridingUid{0};
        std::atomic<int> javaPassengerIndex{0}, javaPassengerCount{0};
        std::atomic<bool> ridingDriver{false};
        std::atomic<uint64_t> predictedVehicleRuntime{0};
        std::optional<std::array<float, 3>> ownSeatOffset;
        std::string ownNameTag;
        std::mutex vehicleCorrectionMutex;
        std::deque<VehicleCorrection> vehicleCorrections;
        proto::ItemV4 extraRaw[20];
        proto::ItemV4 horseRaw[17];
        int horseWindow = -1;
        proto::ItemV4 chestRaw[54];
        // Contents a server sent for a container window before (or between) its ContainerOpen.
        // Some servers send InventoryContent first; the open would otherwise wipe it.
        struct PendingWindow {
            std::map<int, proto::ItemV4> slots;
            int size = 0;
            std::chrono::steady_clock::time_point at;
        };
        std::map<int, PendingWindow> pendingWindows;
        int chestWindow = -1;
        bool chestJustOpened = false;
        proto::ContainerSlotType chestSlotType = proto::ContainerSlotType::Container;
        // Session of the open 26.70 virtual container (VirtualContainerOpen), closed with
        // VirtualContainerClose instead of ContainerClose; set when the server asked to close it.
        std::optional<uint64_t> virtualContainerSession;
        bool virtualCloseRequested = false;
        std::chrono::steady_clock::time_point invServerAt[36]{};
        struct RecipeIngredientInfo {
            bool empty = true;
            std::string name, tag;
            int meta = 0;
        };
        struct RecipeInfo {
            bool shaped = false;
            bool alwaysUnlocked = true;
            std::string id;
            int w = 0, h = 0;
            std::vector<RecipeIngredientInfo> in;
            proto::ItemV4 out;
            ItemStackInfo outInfo;
            uint32_t netId = 0;
        };
        std::vector<RecipeInfo> recipes;
        perlin::recipes::Unlocks recipeUnlocks;
        bool RecipeBookUsesUnlocks() const;
        bool RecipeOutputUnlockedLocked(const RecipeInfo& recipe) const;
        std::map<int32_t, std::string> invSummaries;
        struct InvSnapshot {
            InventoryView view;
            proto::ItemV4 raw[36];
            proto::ItemV4 extra[20];
            proto::ItemV4 chest[54];
            proto::ItemV4 horse[17];
            uint64_t containerGeneration = 0, stateRevision = 0;
            perlin::inventory::PredictionJournal<kInvTotal> journal;
            const proto::ItemV4& Raw(int address) const;
            const ItemStackInfo& Info(int address) const;
        };
        uint64_t invContainerGeneration = 0;
        InvSnapshot CaptureInventoryLocked() const;
        void RecordInventoryPredictionLocked(InvSnapshot& snapshot);
        void RollbackInventoryLocked(const InvSnapshot& snapshot);
        void ForgetInventoryRequestsLocked(bool rollback);
        std::map<int32_t, InvSnapshot> invSnapshots;
        // Authoritative write generations distinguish even byte-identical
        // corrections from unrelated slot/category updates during a send.
        uint64_t itemStateRevision = 0;
        std::array<uint64_t, kInvTotal> itemSlotRevisions{};
        std::map<std::string, uint64_t, std::less<>> itemCooldownRevisions;
        bool BuildLegacyInventoryLocked(const InvSnapshot& before, proto::InventoryTransactionPacket& packet);
        int WearableSwapSlotLocked(int heldAddress, bool creative);
        int craftedRecipe = -1;
        std::atomic_flag invPumping = ATOMIC_FLAG_INIT;
        std::deque<std::function<bool(proto::ItemStackRequest&)>> invQueue;
        bool invCloseWanted = false;
        std::map<int32_t, std::chrono::steady_clock::time_point> invInFlight;
        void InvRecomputeOutputLocked();
        ItemStackInfo& InvInfoLocked(int addr);
        proto::ItemV4& InvRawLocked(int addr);
        void InvEnqueue(std::function<bool(proto::ItemStackRequest&)> op);
        bool SendCloseNow();
        void ResetContainerStateLocked();
        struct ActiveEffect {
            int id = 0;
            int amplifier = 0;
            int32_t duration = 0;
            uint64_t appliedTick = 0;
            bool ambient = false, particles = true;
        };
        std::vector<ActiveEffect> activeEffects;
        std::vector<EffectUpdate> pendingEffectUpdates;
        std::vector<ServerMovementEffect> pendingMovementEffects;
        bool inventoryOpen = false, serverClosedInventory = false, workbenchOpen = false,
             workbenchJustOpened = false;
        bool horseJustOpened = false;
        int inventoryWindow = 0;
        proto::WindowType inventoryWindowType = proto::WindowType::Inventory;
        proto::WindowType serverCloseWindowType = proto::WindowType::None;
        std::atomic<int64_t> ownInventoryAskedAt{0};
        static constexpr int32_t kFirstStackRequestId = -3;
        int32_t nextStackRequestId = kFirstStackRequestId;
        bool SendDropRequest(int slot, int count);
        std::map<int, std::string> itemNames;
        std::map<std::string, itemcooldown::Definition, std::less<>> itemCooldownDefinitions;
        itemcooldown::State itemCooldowns;
        bool ItemOnCooldownLocked(const proto::ItemV4& item,
                                  std::optional<itemcooldown::Type> action = std::nullopt) const;
        CreativeCatalog creative;
        std::map<uint32_t, proto::ItemV4> creativeRaw;
        std::map<uint64_t, proto::ItemV4> droppedRaw;
        TitleText titleText;
        void PushChat(const std::string& line);
        void PushJavaChat(java::RichChat line);
        std::mutex chatMutex;
        std::vector<java::RichChat> chatInbox;
        void PushSound(SoundRequest request);
        std::mutex soundMutex;
        std::vector<SoundRequest> soundInbox;
        std::mutex particleMutex;
        std::vector<ParticleEvent> particleInbox;
        void PushParticle(ParticleEvent event);

        bool cacheStatusSent = false;
        bool packsCompletedSent = false;
        std::atomic<int> lastRequestedChunkRadius{0};
    };

}
