#pragma once

#include <future>
#include "client/systems/multiplayer/MoveInput.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "network/java/1.20.1/Java1201.hpp"
#include "network/java/1.20.1/Java1201Chat.hpp"
#include "network/java/1.20.1/Java1201Pack.hpp"
#include "network/java/1.20.1/Java1201Play.hpp"

#include <unordered_map>
#include "network/java/JavaConnection.hpp"
#include "network/java/JavaTextures.hpp"
#include "network/java/JavaTeams.hpp"
#include "network/java/JavaMovement.hpp"
#include "network/java/JavaPlayState.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/1.12.2/Java1122Combat.hpp"
#include "network/java/1.12.2/Java1122Extras.hpp"
#include "client/systems/model/EntityTracker.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perlin::java {
    struct PlayState {
        void ClearSkinRequests();
        void ResetWorldExtras();
        void ResetMovementHistory();
        bool modern = false;
        std::string profileId;
        java::v763::Dimensions dimensions;
        java::v763::ChatTypes chatTypes;
        std::unordered_map<std::string, uint8_t> localBiomes;
        std::vector<uint8_t> biomeIds;
        java::v763::Dimension dimension;
        std::string worldKey;
        std::unordered_map<uint32_t, std::pair<uint16_t, uint16_t>> modernBlocks;
        java::v763::BlockPredictions predictions;
        movement::MoveInput::JavaCollisionPose collisionPose;
        std::mutex chatMutex;
        java::v763::ChatHistory chatHistory;
        java::v763::ChatSigner chatSigner;
        java::v763::PlayState state1201;
        std::shared_ptr<const java::v763::AdvancementTree> advancementTree;
        java::v763::TrimRegistry trims;
        std::unordered_map<uint32_t, std::vector<uint32_t>> passengers;
        float eyeHeight = 1.62f;
        std::vector<perlin::session::ItemStackInfo> recipeOutputs;
        struct JavaChatPeer {
            java::v763::Uuid session{};
            java::Bytes publicKey;
            int64_t expires = 0;
            int64_t lastIndex = -1;
        };
        std::map<java::v763::Uuid, JavaChatPeer> chatPeers;
        bool secureChat = false;
        uint32_t sequence = 0;
        java::v763::AttackCooldown attack1201;
        uint32_t menuState = 0, playerState = 0;
        std::atomic<uint64_t> packSerial{0};
        std::array<std::vector<java::Slot>, 12> creativeTabs;
        uint32_t completionId = 0;

        bool localAppearance = false;
        java::Connection::Authorize authorize;
        std::array<uint16_t, 4096> blocks{};
        std::array<bool, 4096> blocksKnown{};
        java::Inventory inventory;
        java::AnvilName anvil;
        std::vector<java::Trade> trades;
        int tradeIndex = 0, tradeUsed = -1;
        std::array<java::Slot, 2> windowSeen{};
        bool beaconBuilt = false;
        std::array<java::Slot, 46> creativeSnapshot{};
        // Recipe and advancement changes hold worldExtraMutex. Boss IDs use serverUi.mutex and cooldowns use statusMutex.
        std::set<uint32_t> recipes1122, highlightedRecipes1122;
        java::v1122::AdvancementState advancements1122;
        std::string advancementTab1122;
        bool recipeBookOpen1122 = false, recipeBookFilter1122 = false;
        std::optional<std::pair<int, uint32_t>> lastRecipe1122;
        std::map<std::string, int64_t> bossIds;
        int64_t bossSerial = 0;
        std::map<int, int> cooldowns1122;
        std::pair<int, int> creativeDrag{0, 0};
        std::vector<int> creativeDragSlots;
        std::map<uint64_t, std::pair<std::string, std::string>> commandMinecarts;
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
        std::map<uint32_t, JavaLocalForm> forms;
        uint32_t formSerial = 0;
        struct JavaPackJob {
            std::string path, hash;
            bool valid = true;
            std::atomic<bool> done{false}, taken{false}, cancel{false};
        };
        std::mutex packMutex;
        std::shared_ptr<JavaPackJob> packJob;
        std::array<std::optional<java::Slot>, 110> slotViewCache;
        struct JavaClickRequest {
            int slot, button, mode;
        };
        std::deque<JavaClickRequest> clicks;
        std::deque<uint16_t> pendingClicks;
        std::chrono::steady_clock::time_point clickAt{};
        int lastClickAddr = -1;
        std::chrono::steady_clock::time_point lastClickAt{};
        bool awaitWindowSync = false, awaitCursorSync = false;
        bool closeWanted = false;
        bool serverClosed = false;
        bool joined = false, skyLight = true;
        int wireDimension = 0;
        java::WorldBorder border;
        java::PluginState plugins;
        java::CombatEvent combat;
        std::map<std::string, int32_t> statistics;
        std::atomic<uint64_t> cameraEntity{0};
        std::map<uint64_t, std::chrono::steady_clock::time_point> lightning;
        // Firework attachment metadata, guarded by worldExtraMutex.
        std::set<uint64_t> attachedRockets;
        std::optional<std::string> completionPending;
        std::optional<std::pair<std::string, std::vector<std::string>>> completion;
        std::array<double, 3> position{};
        bool sentSprint = false, sentSneak = false;
        int sentHeldSlot = 0;
        int sentViewDistance = -1;
        bool invulnerable = false;
        std::atomic<int> sprintState{-1};
        java::MovementAttribute movementAttribute;
        java::v1122::AttackCooldown attackCooldown;
        std::optional<std::array<int, 3>> lookBlock;
        std::optional<java::Textures> ownTextures;
        struct JavaSkinRequest {
            std::string uuid;
            java::Textures textures;
        };
        struct JavaSkinJob {
            JavaSkinRequest request;
            std::future<std::shared_ptr<const entity::SkinData>> result;
        };
        std::deque<JavaSkinRequest> skinQueue;
        std::vector<JavaSkinJob> skinJobs;
        std::map<std::string, java::Textures> skinRequests;
        std::map<std::string, std::shared_ptr<const entity::SkinData>> skinCache;
        std::map<std::string, int64_t> scoreIds;
        java::TeamBook teams;
        std::chrono::steady_clock::time_point teamWarningAt{};
        std::array<std::string, 19> displayObjectives{};
        std::map<std::array<uint16_t, 7>, uint16_t> appearanceCache;
    };
}
