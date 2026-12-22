#pragma once
#include "network/java/1.20.1/Java1201Play.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"

#include "network/java/JavaPlayState.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/model/MapMarker.hpp"
#include "client/systems/multiplayer/MovementSpeedEffect.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaWorldEvents.hpp"
#include "protocol/Packets.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perlin::session {
    struct PlayerPose {
        float x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0, headYaw = 0;
        bool onGround = false;
        bool known = false;
    };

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
        bool warning = false;
    };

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

    struct VehicleCorrection {
        uint64_t tick = 0;
        float pos[3] = {0, 0, 0};
        float delta[3] = {0, 0, 0};
        float rotation[2] = {0, 0};
        std::optional<float> angularVelocity;
        bool onGround = false;
    };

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

    struct CommandResult {
        uint64_t received = 0;
        int success = 0;
        std::string output;
    };

    struct EffectState {
        int id = 0;
        int amplifier = 0;
        int ticks = 0;
        bool ambient = false;
        bool particles = true;
    };

    struct MovementAttributeState {
        bool known = false;
        std::vector<proto::PlayerAttributesEntryModifiersEntry> modifiers;
        std::array<MovementSpeedEffect, physics::bds::kEffectSpeedModifiers.size()> speedEffects{};
        std::array<float, 3> base{};
        std::array<float, 2> limits{};
        float value = 0.1f;
        float previousDefault = 0.0f;
        int pendingDefaultFrames = 0;
    };

    struct AttributeUpdate {
        uint64_t tick = 0;
        std::vector<proto::PlayerAttributesEntry> attributes;
    };

    struct FreezeUpdate {
        uint64_t tick = 0;
        float strength = 0;
    };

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
        int32_t loopCount = 0; // Extra plays; negative repeats until stopped.
        bool bypassListenerRangeCheck = false;
        bool serverInitiated = false;
        std::optional<float> playbackPositionSeconds;
        std::optional<uint32_t> javaSource;
        float controlValue = 0.0f, controlDuration = 0.0f;
    };

    struct ParticleEvent {
        int event = 0;
        double x = 0, y = 0, z = 0;
        int32_t data = 0;
        std::string name;
        std::string molang;
        std::optional<java::ParticleBurst> javaBurst;
        std::optional<uint32_t> javaCriticalTarget;
    };

    struct PendingPlace {
        int x = 0, y = 0, z = 0;
        std::chrono::steady_clock::time_point at;
        bool active = false;
        int32_t held = 0;
        bool answered = false;
        uint64_t generation = 0;
    };

    struct TabPlayer {
        std::string uuid, name;
        std::shared_ptr<const entity::SkinData> skin;
        int64_t uid = 0;
        int perm = -1;
        int javaGameMode = -1;
        int javaLatency = -1;
        std::optional<std::string> javaDisplayName{};
    };

    struct BlockCrack {
        int x, y, z, stage;
    };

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

    struct ScreenAnimation {
        int effect = -1;
        std::chrono::steady_clock::time_point started;
    };

    struct HurtSource {
        bool known = false;
        float dx = 0, dz = 0;
        uint32_t serial = 0;
    };

    struct ReplayClientEvent {
        enum class Kind { Swing, BlockAction, Hotbar } kind = Kind::Swing;
        uint32_t action = 0;
        int x = 0, y = 0, z = 0, face = 0;
        int slot = 0;
    };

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
        CrossbowState crossbow;
        bool hasColor = false;
        int32_t color = 0;
        int nbtTags = 0;
        std::vector<std::pair<int, int>> enchants;
        std::vector<std::string> lore;

        std::vector<std::string> canDestroy;
        int networkId = 0;
        std::string headTexture;
        std::optional<int64_t> mapId;
        std::vector<std::string> canPlaceOn;
        bool Empty() const {
            return name.empty() || count <= 0;
        }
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
        ItemStackInfo hotbar[inventory::kHotbarCount];
        ItemStackInfo main[inventory::kMainCount];
        ItemStackInfo offhand;
        ItemStackInfo armor[4];
        ItemStackInfo craft[4];
        ItemStackInfo work[9];
        ItemStackInfo output;
        ItemStackInfo cursor;
        int selected = 0;
        ItemStackInfo horse[inventory::kHorseCount];
        bool horseOpen = false;
        int horseChestSlots = 0;
        int64_t horseEntity = 0;
        std::vector<ItemStackInfo> chest = std::vector<ItemStackInfo>(inventory::kChestCount);
        bool chestOpen = false;
        bool virtualContainer = false;
        int chestSlots = 0;
        std::string chestTitle;
        std::string chestCustomName;

        bool chestFitRows = false;
        int furnaceKind = -1;
    };

    struct FurnaceProgress {
        float cook = 0, burn = 0;
    };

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

    struct EffectUpdate {
        uint64_t tick = 0;
        int id = 0, amplifier = 0;
        bool active = false;
        int32_t duration = 0;
        bool ambient = false;
        bool particles = true;
    };

    struct MotionUpdate {
        uint64_t tick = 0;
        std::array<double, 3> velocity{};
    };

    struct ServerMovementEffect {
        uint32_t type = 0;
        int32_t duration = 0;
        uint64_t tick = 0;
    };

    struct RecipeEntry {
        int index = 0;
        bool craftable = false;
        ItemStackInfo out;
    };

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
        std::vector<MapMarker> markers;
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
}
