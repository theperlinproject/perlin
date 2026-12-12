#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaLegacyText.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "network/java/JavaTarget.hpp"
#include "network/java/JavaWorldEvents.hpp"
#include "network/java/JavaWire.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "client/systems/multiplayer/java/shared/PacketSupport.hpp"

namespace perlin {
    using namespace java_session_detail;

    void GameSession::SelectJavaVersion(java::Version version) {
        // A session's protocol must not change after its connection has started.
        if (state != State::Disconnected || JavaTransport())
            return;
        if (auto selected = java::session::Create(version)) {
            StopChunkWorker();
            javaSession = std::move(selected);
            javaPlay.modern = version == java::Version::Release1201;
        }
    }

    void GameSession::SetJavaProfileId(std::string uuid) {
        javaPlay.profileId = std::move(uuid);
    }

    bool GameSession::ConnectJava(const std::string& host, uint16_t port) {
        if (Cancelled())
            return false;
        if (!javaPlay.authorize && !java::Loopback(host)) {
            FailConnect(
                "Select a verified Java Account before joining a remote Java server. Offline accounts are for local testing.");
            return false;
        }
        if (!javaSession)
            return false;
        const auto javaVersion = javaSession->Protocol();
        connectionState.serverAddress = host + ":" + std::to_string(port);
        connectionState.lastHost = host;
        connectionState.lastPort = port;
        const auto* profile = java::FindVersion(javaVersion);
        if (!profile) {
            FailConnect("Unsupported Java protocol");
            return false;
        }
        connectionState.gameVersion = std::string(profile->name);
        connectionState.serverProtocol = static_cast<int>(javaVersion);
        netLevel.SetJavaProtocol(static_cast<uint32_t>(javaVersion));
        loadProgress.grantedRadius = loadProgress.chunkRadius;
        ResetJavaConnection();
        blockPalette.SetSequential(false);
        state = State::Connecting;
        Log("java", "connecting to {} (protocol {})", connectionState.serverAddress,
            static_cast<int>(javaVersion));
        if (!javaSession->Open(host, port, playerName, javaPlay.authorize, javaPlay.profileId)) {
            FailConnect(JavaTransport()->Error().empty() ? "Invalid Java address or username"
                                                         : JavaTransport()->Error());
            return false;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!Cancelled() && state != State::InGame && state != State::Failed) {
            Update();
            if (std::chrono::steady_clock::now() > deadline) {
                FailConnect("Java world login timed out");
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return !Cancelled() && state == State::InGame;
    }
    void GameSession::UpdateJava() {
        if (!JavaTransport() || state == State::Disconnected || state == State::Failed)
            return;
        JavaTransport()->Poll([this](uint32_t id, java::Reader& p) {
            return HandleJavaPacket(id, p);
        });
        if (JavaTransport()->GetState() == java::Connection::State::Play) {
            JavaInventoryPump();
            PumpJavaSkins();
        }
        const auto now = std::chrono::steady_clock::now();
        for (auto it = javaPlay.lightning.begin(); it != javaPlay.lightning.end();) {
            if (now >= it->second) {
                entities.RemoveRuntime(it->first);
                it = javaPlay.lightning.erase(it);
            } else
                ++it;
        }
        networkStats.txPackets = JavaTransport()->TxPackets();
        networkStats.txBytes = JavaTransport()->TxBytes();
        networkStats.SetJavaTotals(JavaTransport()->RxBytes(), JavaTransport()->RxPackets());
        if (JavaTransport()->GetState() == java::Connection::State::Failed) {
            auto reason = Chat(JavaTransport()->Error());
            SetDisconnectInfo(-1, reason, true);
            FailConnect(reason);
            Log("java", "{}", reason);
        }
    }

    bool GameSession::JoinJavaWorld(uint32_t eid, uint8_t mode, int dim, int difficulty, bool flat) {
        // GameType.getByID(mode & ~8): unknown ids are Survival.
        const int baseMode = mode & ~8;
        const int joinType = baseMode == 3 ? 6 : (baseMode >= 0 && baseMode <= 2 ? baseMode : 0);
        motionState.runtimeId = eid;
        motionState.uniqueId = eid;
        worldState.hardcore = (mode & 8) != 0;
        playerState.isFlying = false;
        JavaApplyGameType(joinType);
        javaPlay.skyLight = dim == 0;
        javaPlay.wireDimension = dim;
        worldState.dimensionId = Dimension(dim);
        worldState.flatWorld = flat;
        motionState.DismountJava();
        javaPlay.passengers.clear();
        javaPlay.eyeHeight = 1.62f;
        javaPlay.cameraEntity = 0;
        {
            std::lock_guard lock(worldState.settingsMutex);
            worldState.settings.known = true;
            worldState.settings.difficulty = difficulty;
            worldState.settings.worldGameMode = playerState.gameType;
        }
        playerName = JavaTransport()->Username();
        connectionState.playerUuid = java::CanonicalUuid(JavaTransport()->UUID());
        entities.SetSelf(motionState.runtimeId, connectionState.playerUuid);
        {
            std::lock_guard lock(serverUi.tabMutex);
            auto textures = javaPlay.ownTextures.value_or(java::Textures{});
            if (!javaPlay.ownTextures)
                textures.slim = java::DefaultSlim(connectionState.playerUuid);
            QueueJavaSkin(connectionState.playerUuid, textures);
        }
        worldState.serial = NextJavaWorld();
        javaPlay.joined = true;
        JavaSendClientSettings();
        java::Writer brand;
        brand.String(javaPlay.modern ? "minecraft:brand" : "MC|Brand");
        brand.String("vanilla");
        SendJava(0x17, brand);

        if (javaPlay.modern) {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
            java::Writer session;
            if (javaPlay.chatSigner.Announce(connectionState.playerUuid, millis, session))
                return JavaTransport()->Send(0x06, session.bytes);
        }

        return true;
    }

    bool GameSession::RespawnJavaWorld(uint8_t mode, int dim, int difficulty, bool flat,
                                       bool dimensionChanged) {
        Log("java", "respawn dimension {} -> {} (reload={})", javaPlay.wireDimension, dim, dimensionChanged);
        loadProgress.initializedSent = false;
        loadProgress.gotSpawn = false;
        loadProgress.haveStartPos = false;
        {
            std::lock_guard lock(blockChanges.crackMutex);
            blockChanges.crackStates.clear();
        }
        DropFormsForWorldChange();
        ResetJavaPlayExtras(false);
        // Compare the wire IDs, not the three render dimensions: proxy IDs can map to the same render dimension.
        // A normal same-dimension death keeps the existing WorldClient, just as vanilla does.
        if (dimensionChanged) {
            netLevel.Clear();
            blockEntities.Clear();
            entities.Clear();
            entities.SetSelf(motionState.runtimeId, connectionState.playerUuid);
            worldState.haveWorldSpawn = false;
            for (const auto& [uuid, texture] : javaPlay.skinRequests) {
                if (auto cached = javaPlay.skinCache.find(SkinCacheKey(texture));
                    cached != javaPlay.skinCache.end())
                    entities.SetSkin(uuid, cached->second);
            }
        }
        motionState.serverMotions.clear();
        // Minecraft.setDimensionAndSpawnPlayer creates a new EntityPlayerSP: empty inventory,
        // hotbar slot 0, a new player container, default attributes and no vehicle. The
        // controller (and the hotbar slot it last reported) is kept.
        {
            std::lock_guard lock(statusMutex);
            const bool wasOpen = inventoryState.inventoryOpen || javaPlay.inventory.window;
            ResetJavaWindowLocked();
            javaPlay.inventory.ResetPlayer();
            javaPlay.creativeSnapshot = {};
            inventory.selected = 0;
            javaPlay.slotViewCache = {};
            SyncJavaInventoryLocked();
            javaPlay.serverClosed = wasOpen;
            playerState.activeEffects.clear();
            javaPlay.cooldowns1122.clear();
            playerState.vitals.maxHealth = 20;
        }
        {
            std::lock_guard lock(playerState.attrMutex);
            playerState.ownAttributes["minecraft:movement"] = 0.1f;
            ResetJavaAttributesLocked();
        }
        javaPlay.sprintState = -1;
        motionState.DismountJava();
        javaPlay.passengers.clear();
        javaPlay.eyeHeight = 1.62f;
        javaPlay.cameraEntity = 0;
        SetJavaSleeping(motionState.runtimeId, false);
        motionState.pose = {};
        javaSession->ResetMovement();
        javaPlay.position = {};
        javaPlay.sentSprint = javaPlay.sentSneak = false;
        javaPlay.skyLight = dim == 0;
        javaPlay.wireDimension = dim;
        worldState.dimensionId = Dimension(dim);
        worldState.flatWorld = flat;
        playerState.isFlying = false;
        JavaApplyGameType(mode == 3 ? 6 : (mode <= 2 ? static_cast<int>(mode) : 0));
        worldState.serial = NextJavaWorld();
        {
            std::lock_guard lock(worldState.settingsMutex);
            worldState.settings.difficulty = difficulty;
            worldState.settings.worldGameMode = playerState.gameType;
        }
        {
            std::lock_guard lock(playerState.deathMutex);
            playerState.deathPending = false;
        }
        return true;
    }

}
