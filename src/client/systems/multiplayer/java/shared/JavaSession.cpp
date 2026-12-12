#include "client/systems/multiplayer/GameSession.hpp"
#include "network/JavaChunks.hpp"
#include "network/Java1122SessionWire.hpp"
#include "network/Java1122Registry.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/JavaChat.hpp"
#include "network/JavaLegacyText.hpp"
#include "network/JavaEntityMetadata.hpp"
#include "network/JavaLegacyBlocks.hpp"
#include "network/JavaTarget.hpp"
#include "network/JavaWorldEvents.hpp"
#include "network/JavaWire.hpp"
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
            javaModern = version == java::Version::Release1201;
        }
    }

    void GameSession::SetJavaProfileId(std::string uuid) {
        javaProfileId = std::move(uuid);
    }

    bool GameSession::ConnectJava(const std::string& host, uint16_t port) {
        if (Cancelled())
            return false;
        if (!javaAuthorize && !java::Loopback(host)) {
            FailConnect(
                "Select a verified Java Account before joining a remote Java server. Offline accounts are for local testing.");
            return false;
        }
        if (!javaSession) return false;
        const auto javaVersion = javaSession->Protocol();
        serverAddress = host + ":" + std::to_string(port);
        lastHost = host;
        lastPort = port;
        const auto* profile = java::FindVersion(javaVersion);
        if (!profile) {
            FailConnect("Unsupported Java protocol");
            return false;
        }
        gameVersion = std::string(profile->name);
        serverProtocol = static_cast<int>(javaVersion);
        netLevel.SetJavaProtocol(static_cast<uint32_t>(javaVersion));
        javaDimensions.clear();
        JavaCancelPack();
        javaModernBlocks.clear();
        javaWorldKey.clear();
        javaChatHistory = {};
        javaChatSigner = {};
        javaPlay = {};
        javaAdvancementTree.reset();
        javaTrims = {};
        javaRecipeOutputs.clear();
        javaChatPeers.clear();
        javaSecureChat = false;
        javaSequence = javaPlayerState = javaMenuState = 0;
        grantedRadius = chunkRadius;
        javaJoined = false;
        javaSkyLight = true;
        javaWireDimension = 0;
        ResetJavaPlayExtras(true);
        javaSkinRequests.clear();
        javaSkinQueue.clear();
        javaSkinCache.clear();
        {
            std::lock_guard lock(crackMutex);
            crackStates.clear();
        }
        {
            std::lock_guard lock(tabMutex);
            tabPlayers.clear();
            javaTabHeader.clear();
            javaTabFooter.clear();
        }
        {
            std::lock_guard lock(attrMutex);
            javaMovementAttribute = {};
            javaAttack1201 = {};
            javaAttackCooldown = {};
            ownFlagWords[0] &= ~(uint64_t(entity::flag::Gliding) | uint64_t(entity::flag::UsingItem));
            serverUsingItem = false;
            serverStoppedUsingItem = false;
        }
        javaSprintState = -1;
        javaBlocksKnown.fill(false);
        javaCreativeSnapshot = {};
        javaCommandMinecarts.clear();
        javaAppearanceCache.clear();
        javaSession->ResetMovement();
        javaPosition = {};
        javaSentSprint = javaSentSneak = false;
        javaSentHeldSlot = 0;
        javaSentViewDistance = -1;
        javaInvulnerable = false;
        ridingUid = 0;
        ridingDriver = false;
        javaPassengerIndex = javaPassengerCount = 0;
        {
            std::lock_guard lock(worldExtraMutex);
            javaLookBlock.reset();
            javaRecipes1122.clear();
            javaHighlightedRecipes1122.clear();
            javaAdvancements1122.Clear();
            javaAdvancementTab1122.clear();
            javaRecipeBookOpen1122 = javaRecipeBookFilter1122 = false;
            javaLastRecipe1122.reset();
        }
        javaScoreIds.clear();
        javaTeamWarningAt = {};
        {
            std::lock_guard lock(serverUiMutex);
            javaTeams.Clear();
            bossBars.clear();
            javaBossIds.clear();
            javaBossSerial = 0;
            javaDisplayObjectives = {};
            objectives.clear();
            scoreValues.clear();
            sidebarObjective.clear();
            scoreboardCache.Invalidate();
        }
        {
            std::lock_guard lock(statusMutex);
            javaInventory = {};
            javaInventory.hasOffhand = IsJava1122() || javaModern;
            javaCreativeTabs = {};
            if (javaModern) {
                javaInventory.shieldId = java::v763::ItemStack(java::v763::ItemId("minecraft:shield"), 1).id;
                javaInventory.takeCraftingResult = java::v763::TakeCraftingResult;
            }
            javaCooldowns1122.clear();
            javaSlotViewCache = {};
            ResetJavaWindowLocked();
            javaServerClosed = false;
        }
        blockPalette.SetSequential(false);
        state = State::Connecting;
        Log("java", "connecting to {} (protocol {})", serverAddress, static_cast<int>(javaVersion));
        if (!javaSession->Open(host, port, playerName, javaAuthorize, javaProfileId)) {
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
        JavaTransport()->Poll([this](uint32_t id, java::Reader& p) { return HandleJavaPacket(id, p); });
        if (JavaTransport()->GetState() == java::Connection::State::Play) {
            JavaInventoryPump();
            PumpJavaSkins();
        }
        const auto now = std::chrono::steady_clock::now();
        for (auto it = javaLightning.begin(); it != javaLightning.end();) {
            if (now >= it->second) {
                entities.RemoveRuntime(it->first);
                it = javaLightning.erase(it);
            } else
                ++it;
        }
        txPackets = JavaTransport()->TxPackets();
        txBytes = JavaTransport()->TxBytes();
        rxBytes = JavaTransport()->RxBytes();
        diagPackets = JavaTransport()->RxPackets();
        if (JavaTransport()->GetState() == java::Connection::State::Failed) {
            auto reason = Chat(JavaTransport()->Error());
            SetDisconnectInfo(-1, reason, true);
            FailConnect(reason);
            Log("java", "{}", reason);
        }
    }
    void GameSession::ResetJavaPlayExtras(bool newConnection) {
        javaCameraEntity = 0;
        SetJavaSleeping(runtimeId, false);
        for (const auto& [eid, at] : javaLightning)
            entities.RemoveRuntime(eid);
        javaLightning.clear();
        std::lock_guard lock(worldExtraMutex);
        javaBorder = {};
        javaCombat = {};
        javaAttachedRockets.clear();
        javaCompletion.reset();
        javaCompletionPending.reset();
        if (newConnection) {
            javaPlugins = {};
            javaStatistics.clear();
            maps.clear();
        }
    }
    void GameSession::SetJavaSleeping(uint64_t eid, bool asleep) {
        if (eid == runtimeId) {
            std::lock_guard lock(attrMutex);
            const auto flag = proto::FlagsMetadataFlags2::Sleeping;
            if (asleep)
                ownFlagWords[1] |= flag;
            else
                ownFlagWords[1] &= ~static_cast<uint64_t>(flag);
            ownFlagWordsKnown[1] = true;
        }
        entities.SetSleeping(eid, asleep, true);
    }
    bool GameSession::SendStopSleeping() {
        if (!IsJava())
            return SendPlayerAction(6, 0, 0, 0, 0);
        java::Writer p;
        p.Var(static_cast<uint32_t>(runtimeId));
        p.Var(2);
        p.Var(0);
        return SendJava(0x0b, p);
    }
    bool GameSession::RequestJavaCompletion(const std::string& text) {
        if (!IsJava() || !Initialized() || text.empty() || text.size() > 1024)
            return false;
        {
            std::lock_guard lock(worldExtraMutex);
            if (javaCompletionPending)
                return false;
            javaCompletionPending = text;
            javaCompletion.reset();
        }
        if (javaModern) {
            java::Writer request;
            request.Var(++javaCompletionId);
            request.String(text);

            if (JavaTransport() && JavaTransport()->Send(0x09, request.bytes))
                return true;

            std::lock_guard lock(worldExtraMutex);
            javaCompletionPending.reset();
            return false;
        }

        std::optional<std::array<int, 3>> block;
        {
            std::lock_guard lock(worldExtraMutex);
            block = javaLookBlock;
        }
        java::Writer p;
        p.String(text);
        p.U8(block ? 1 : 0);
        if (block)
            p.Position((*block)[0], (*block)[1], (*block)[2]);
        if (SendJava(0x14, p))
            return true;
        std::lock_guard lock(worldExtraMutex);
        javaCompletionPending.reset();
        return false;
    }
    std::optional<std::pair<std::string, std::vector<std::string>>> GameSession::TakeJavaCompletion() {
        std::lock_guard lock(worldExtraMutex);
        auto result = std::move(javaCompletion);
        javaCompletion.reset();
        return result;
    }
    bool GameSession::RequestJavaStatistics() {
        if (!IsJava() || !javaModern || !Initialized())
            return false;

        java::Writer request;
        request.Var(1);
        return SendJava(0x16, request);
    }
    // PlayerCapabilities follow the game type (WorldSettings.GameType.configurePlayerCapabilities).
    void GameSession::JavaApplyGameType(int type) {
        gameType = type;
        ApplyGameTypeAbilities(type);
        if (type == 1) {
            javaInvulnerable = true;
        } else if (type == 6) {
            mayFly = true;
            isFlying = true;
            noClip = true;
            instabuild = false;
            javaInvulnerable = true;
        } else {
            javaInvulnerable = false;
        }
        ++abilitiesSeq;
    }
    bool GameSession::JoinJavaWorld(uint32_t eid, uint8_t mode, int dim, int difficulty, bool flat) {
        // GameType.getByID(mode & ~8): unknown ids are Survival.
        const int baseMode = mode & ~8;
        const int joinType = baseMode == 3 ? 6 : (baseMode >= 0 && baseMode <= 2 ? baseMode : 0);
        runtimeId = eid;
        uniqueId = eid;
        hardcore = (mode & 8) != 0;
        isFlying = false;
        JavaApplyGameType(joinType);
        javaSkyLight = dim == 0;
        javaWireDimension = dim;
        dimensionId = Dimension(dim);
        flatWorld = flat;
        ridingUid = 0;
        ridingDriver = false;
        javaPassengerIndex = javaPassengerCount = 0;
        javaPassengers.clear();
        javaEyeHeight = 1.62f;
        javaCameraEntity = 0;
        {
            std::lock_guard lock(worldMutex);
            world.known = true;
            world.difficulty = difficulty;
            world.worldGameMode = gameType;
        }
        playerName = JavaTransport()->Username();
        playerUuid = java::CanonicalUuid(JavaTransport()->UUID());
        entities.SetSelf(runtimeId, playerUuid);
        {
            std::lock_guard lock(tabMutex);
            auto textures = javaOwnTextures.value_or(java::Textures{});
            if (!javaOwnTextures)
                textures.slim = java::DefaultSlim(playerUuid);
            QueueJavaSkin(playerUuid, textures);
        }
        worldSerial = NextJavaWorld();
        javaJoined = true;
        JavaSendClientSettings();
        java::Writer brand;
        brand.String(javaModern ? "minecraft:brand" : "MC|Brand");
        brand.String("vanilla");
        SendJava(0x17, brand);

        if (javaModern) {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
            java::Writer session;
            if (javaChatSigner.Announce(playerUuid, millis, session))
                return JavaTransport()->Send(0x06, session.bytes);
        }

        return true;
    }

    bool GameSession::RespawnJavaWorld(uint8_t mode, int dim, int difficulty, bool flat,
                                       bool dimensionChanged) {
        Log("java", "respawn dimension {} -> {} (reload={})", javaWireDimension, dim, dimensionChanged);
        initializedSent = false;
        gotSpawn = false;
        haveStartPos = false;
        {
            std::lock_guard lock(crackMutex);
            crackStates.clear();
        }
        DropFormsForWorldChange();
        ResetJavaPlayExtras(false);
        // Compare the wire IDs, not the three render dimensions: proxy IDs can map to the same render dimension.
        // A normal same-dimension death keeps the existing WorldClient, just as vanilla does.
        if (dimensionChanged) {
            netLevel.Clear();
            blockEntities.Clear();
            entities.Clear();
            entities.SetSelf(runtimeId, playerUuid);
            haveWorldSpawn = false;
            for (const auto& [uuid, texture] : javaSkinRequests) {
                if (auto cached = javaSkinCache.find(SkinCacheKey(texture)); cached != javaSkinCache.end())
                    entities.SetSkin(uuid, cached->second);
            }
        }
        serverMotions.clear();
        // Minecraft.setDimensionAndSpawnPlayer creates a new EntityPlayerSP: empty inventory,
        // hotbar slot 0, a new player container, default attributes and no vehicle. The
        // controller (and the hotbar slot it last reported) is kept.
        {
            std::lock_guard lock(statusMutex);
            const bool wasOpen = inventoryOpen || javaInventory.window;
            ResetJavaWindowLocked();
            javaInventory.ResetPlayer();
            javaCreativeSnapshot = {};
            inventory.selected = 0;
            javaSlotViewCache = {};
            SyncJavaInventoryLocked();
            javaServerClosed = wasOpen;
            activeEffects.clear();
            javaCooldowns1122.clear();
            vitals.maxHealth = 20;
        }
        {
            std::lock_guard lock(attrMutex);
            ownAttributes["minecraft:movement"] = 0.1f;
            javaMovementAttribute = {};
            javaAttack1201 = {};
            javaAttackCooldown = {};
            ownFlagWords[0] &= ~(uint64_t(entity::flag::Gliding) | uint64_t(entity::flag::UsingItem));
            serverUsingItem = false;
            serverStoppedUsingItem = false;
        }
        javaSprintState = -1;
        ridingUid = 0;
        ridingDriver = false;
        javaPassengerIndex = javaPassengerCount = 0;
        javaPassengers.clear();
        javaEyeHeight = 1.62f;
        javaCameraEntity = 0;
        SetJavaSleeping(runtimeId, false);
        pose = {};
        javaSession->ResetMovement();
        javaPosition = {};
        javaSentSprint = javaSentSneak = false;
        javaSkyLight = dim == 0;
        javaWireDimension = dim;
        dimensionId = Dimension(dim);
        flatWorld = flat;
        isFlying = false;
        JavaApplyGameType(mode == 3 ? 6 : (mode <= 2 ? static_cast<int>(mode) : 0));
        worldSerial = NextJavaWorld();
        {
            std::lock_guard lock(worldMutex);
            world.difficulty = difficulty;
            world.worldGameMode = gameType;
        }
        {
            std::lock_guard lock(deathMutex);
            deathPending = false;
        }
        return true;
    }

    bool GameSession::SendJava1122(const java::v1122::Packet& packet) {
        return IsJava1122() && javaSession->SendNative({static_cast<uint32_t>(packet.id), packet.body});
    }
    bool GameSession::SendJava(uint32_t id, const java::Writer& packet) {
        if (javaModern)
            return JavaTransport() && SendJava1201(id, packet);

        return javaSession && javaSession->SendShared(id, packet);
    }
    bool GameSession::ReadJavaEntityMetadata(java::Reader& in, uint64_t eid, std::string_view type,
                                             bool player, bool living, std::vector<java::Metadata>& out) {
        return javaSession && javaSession->ReadMetadata(in, type, player, living || eid == runtimeId, out);
    }
    bool GameSession::HandleJavaPacket(uint32_t id, java::Reader& in) {
        if (!javaSession || !java::RegisteredPlay(javaSession->Protocol(), id, true))
            return false;
        if (javaModern)
            return DecodeJava1201(id, in) && in.ok && !in.Remaining();

        id = javaSession->IncomingHandler(id);
        const bool handled = id >= 0x100 ? IsJava1122() && DecodeJava1122Packet(id, in)
                                        : DecodeJavaPacket(id, in);
        return handled && in.ok && in.Remaining() == 0;
    }
    bool GameSession::DecodeJavaPacket(uint32_t id, java::Reader& in) {
        switch (id) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x05:
        case 0x06:
        case 0x07:
        case 0x08:
        case 0x09:
        case 0x04:
            return DecodeJavaPlayerPacket(id, in);
        case 0x0a:
        case 0x0b:
        case 0x0c:
        case 0x0d:
        case 0x0e:
        case 0x0f:
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
        case 0x18:
        case 0x19:
        case 0x1a:
        case 0x1b:
        case 0x1c:
        case 0x1d:
        case 0x1e:
        case 0x1f:
        case 0x20:
            return DecodeJavaEntitiesPacket(id, in);
        case 0x21:
        case 0x22:
        case 0x23:
        case 0x24:
        case 0x25:
        case 0x26:
        case 0x27:
        case 0x28:
        case 0x29:
        case 0x2a:
        case 0x2b:
        case 0x2c:
            return DecodeJavaWorldPacket(id, in);
        case 0x2d:
        case 0x2e:
        case 0x2f:
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
        case 0x38:
        case 0x39:
        case 0x3a:
        case 0x3b:
        case 0x3c:
        case 0x3d:
        case 0x3e:
        case 0x3f:
        case 0x43:
        case 0x44:
        case 0x45:
        case 0x47:
        case 0x48:
        case 0x40:
        case 0x41:
        case 0x42:
        case 0x49:
            return DecodeJavaInterfacePacket(id, in);
        default:
            return false;
        }
    }
}
