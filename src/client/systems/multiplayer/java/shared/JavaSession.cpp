#include "client/systems/multiplayer/GameSession.hpp"
#include "network/Java1201Traits.hpp"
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

namespace perlin {
    using java_session_detail::SaneColumn;
    using java_session_detail::SkinCacheKey;

    namespace {
        std::string Chat(std::string_view raw) {
            return java::ChatText(raw);
        }
        float Angle(uint8_t b) {
            return float(b) * 360.0f / 256.0f;
        }
        uint64_t NextJavaWorld() {
            static std::atomic<uint64_t> serial{1ull << 62};
            return ++serial;
        }
        int Dimension(int d) {
            return d == -1 ? 1 : d == 1 ? 2 : 0;
        }
        std::string MobType(int id, bool modern = false) {
            if (modern) {
                switch (id) {
                case 4: return "minecraft:elder_guardian";
                case 5: return "minecraft:wither_skeleton";
                case 6: return "minecraft:stray";
                case 23: return "minecraft:husk";
                case 27: return "minecraft:zombie_villager";
                case 28: return "minecraft:skeleton_horse";
                case 29: return "minecraft:zombie_horse";
                case 31: return "minecraft:donkey";
                case 32: return "minecraft:mule";
                case 34: return "minecraft:evocation_illager";
                case 35: return "minecraft:vex";
                case 36: return "minecraft:vindicator";
                case 69: return "minecraft:shulker";
                case 102: return "minecraft:polar_bear";
                case 103: return "minecraft:llama";
                case 105: return "minecraft:parrot";
                default: break;
                }
            }
            switch (id) {
            case 30:
                return "minecraft:armor_stand";
            case 53:
                return "minecraft:giant";
            case 63:
                return "minecraft:ender_dragon";
            case 64:
                return "minecraft:wither";
            case 50:
                return "minecraft:creeper";
            case 51:
                return "minecraft:skeleton";
            case 52:
                return "minecraft:spider";
            case 54:
                return "minecraft:zombie";
            case 55:
                return "minecraft:slime";
            case 56:
                return "minecraft:ghast";
            case 57:
                return "minecraft:zombie_pigman";
            case 58:
                return "minecraft:enderman";
            case 59:
                return "minecraft:cave_spider";
            case 60:
                return "minecraft:silverfish";
            case 61:
                return "minecraft:blaze";
            case 62:
                return "minecraft:magma_cube";
            case 65:
                return "minecraft:bat";
            case 66:
                return "minecraft:witch";
            case 67:
                return "minecraft:endermite";
            case 68:
                return "minecraft:guardian";
            case 90:
                return "minecraft:pig";
            case 91:
                return "minecraft:sheep";
            case 92:
                return "minecraft:cow";
            case 93:
                return "minecraft:chicken";
            case 94:
                return "minecraft:squid";
            case 95:
                return "minecraft:wolf";
            case 96:
                return "minecraft:mooshroom";
            case 97:
                return "minecraft:snow_golem";
            case 98:
                return "minecraft:ocelot";
            case 99:
                return "minecraft:iron_golem";
            case 100:
                return "minecraft:horse";
            case 101:
                return "minecraft:rabbit";
            case 120:
                return "minecraft:villager";
            default:
                return {};
            }
        }
        std::string ObjectType(int id, bool modern = false) {
            if (modern) {
                switch (id) {
                case 67: return "minecraft:shulker_bullet";
                case 68: return "minecraft:llama_spit";
                case 79: return "minecraft:evocation_fang";
                case 91: return "minecraft:arrow";
                case 93: return "minecraft:dragon_fireball";
                default: break;
                }
            }
            switch (id) {
            case 1:
                return "minecraft:boat";
            case 2:
                return "minecraft:item";
            case 10:
                return "minecraft:minecart";
            case 50:
                return "minecraft:tnt";
            case 51:
                return "minecraft:ender_crystal";
            case 60:
                return "minecraft:arrow";
            case 61:
                return "minecraft:snowball";
            case 62:
                return "minecraft:egg";
            case 63:
                return "minecraft:fireball";
            case 64:
                return "minecraft:small_fireball";
            case 65:
                return "minecraft:ender_pearl";
            case 66:
                return "minecraft:wither_skull";
            case 70:
                return "minecraft:falling_block";
            case 71:
                return "minecraft:item_frame";
            case 72:
                return "minecraft:eye_of_ender_signal";
            case 73:
                return "minecraft:splash_potion";
            case 75:
                return "minecraft:xp_bottle";
            case 76:
                return "minecraft:fireworks_rocket";
            case 77:
                return "minecraft:leash_knot";
            case 78:
                return "minecraft:armor_stand";
            case 90:
                return "minecraft:fishing_hook";
            default:
                return {};
            }
        }
        glm::dvec3 EntityPosition(java::Reader& in, bool modern) {
            if (modern) {
                std::array<double, 3> pos{};
                if (!java::v1122::ReadEntityPosition(in, pos))
                    in.ok = false;
                return {pos[0], pos[1], pos[2]};
            }
            double x = static_cast<int32_t>(in.U32()) / 32.0, y = static_cast<int32_t>(in.U32()) / 32.0,
                   z = static_cast<int32_t>(in.U32()) / 32.0;
            return {x, y, z};
        }
        glm::dvec3 EntityVelocity(java::Reader& in) {
            double x = java::WireVelocity(in.U16()), y = java::WireVelocity(in.U16()),
                   z = java::WireVelocity(in.U16());
            return {x, y, z};
        }
    }
    void GameSession::SelectJavaVersion(java::Version version) {
        // A session's protocol must not change after its connection has started.
        if (state != State::Disconnected || JavaTransport())
            return;
        if (auto selected = java::session::Create(version)) {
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
        javaModernBlocks.clear();
        javaWorldKey.clear();
        javaChatHistory = {};
        javaChatSigner = {};
        javaPlay = {};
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
        {
            std::lock_guard lock(worldExtraMutex);
            javaLookBlock.reset();
            javaRecipes1122.clear();
            javaHighlightedRecipes1122.clear();
            javaAdvancements1122.clear();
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
        javaPassengers.clear();
        javaControlledVehicle = 0;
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
        javaPassengers.clear();
        javaControlledVehicle = 0;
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
        case 0x00: {
            java::Writer p;
            p.Var(in.Var());
            return in.ok && SendJava(0, p);
        }
        case 0x01: { // Join Game
            const auto eid = in.U32();
            auto mode = in.U8();
            int dim = IsJava1122() ? std::bit_cast<int32_t>(in.U32()) : static_cast<int8_t>(in.U8());
            int difficulty = in.U8();
            in.U8();
            auto type = in.String(64);
            in.U8();
            if (!in.ok)
                return false;
            return JoinJavaWorld(eid, mode, dim, difficulty, type == "flat");
        }
        case 0x02: {
            auto text = java::ReadRichChat(in.String());
            uint8_t where = in.U8();
            if (in.ok) {
                if (where == 2) {
                    std::lock_guard lock(statusMutex);
                    titleText.SetAction(text.text, TitleText::Clock::now());
                } else
                    PushJavaChat(std::move(text));
            }
            return in.ok;
        }
        case 0x03: {
            serverTick = in.U64();
            auto ticks = static_cast<int64_t>(in.U64());
            if (in.ok) {
                NoteTime(ticks == INT64_MIN ? 0 : std::abs(ticks));
                SetDayCycle(ticks >= 0);
            }
            return in.ok;
        }
        case 0x05: {
            int x, y, z;
            in.Position(x, y, z);
            if (in.ok) {
                worldSpawn[0] = x;
                worldSpawn[1] = y;
                worldSpawn[2] = z;
                haveWorldSpawn = true;
            }
            return in.ok;
        }
        case 0x06: {
            float health = in.F32();
            auto hunger = static_cast<int32_t>(in.Var());
            float saturation = in.F32();
            if (!in.ok)
                return false;
            if (!std::isfinite(health))
                health = 0;
            if (!std::isfinite(saturation))
                saturation = 0;
            {
                std::lock_guard lock(statusMutex);
                vitals.health = health;
                vitals.hunger = float(hunger);
                vitals.saturation = saturation;
                vitals.known = true;
            }
            if (health <= 0) {
                std::lock_guard lock(deathMutex);
                deathCause = "";
                deathPending = true;
            }
            return true;
        }
        case 0x07: { // Respawn, including proxy dimension switches on the same connection.
            const int dim = static_cast<int32_t>(in.U32());
            const auto difficulty = in.U8();
            const auto mode = in.U8();
            const auto type = in.String(16 * 4);
            if (!in.ok || in.Remaining())
                return false;
            return RespawnJavaWorld(mode, dim, difficulty, type == "flat", javaWireDimension != dim);
        }
        case 0x08: { // NetHandlerPlayClient.handlePlayerPosLook (relative to the current client pose).
            java::PositionLook previous{javaPosition, pose.yaw, pose.pitch, 0};
            java::session::Correction correction;
            if (!javaJoined || !javaSession->ReadCorrection(in, previous, correction))
                return false;
            const auto& next = correction.pose;
            const auto [x, y, z] = next.position;
            // Protocol 763 applies rotation directly, including accumulated full turns.
            const float yaw = javaModern ? next.yaw : std::fmod(next.yaw, 360.0f);
            const float pitch = javaModern ? next.pitch : std::fmod(next.pitch, 360.0f);
            const bool initial = !pose.known;
            javaPosition = next.position;
            pose = {float(x), float(y), float(z), yaw, pitch, yaw, pose.onGround, true};
            if (initial) {
                startPos[0] = float(x);
                startPos[1] = float(y);
                startPos[2] = float(z);
                haveStartPos = true;
            }
            ServerMotion motion;
            motion.poseChanged = true;
            motion.teleport = true;
            motion.hasRotation = true;
            motion.pos[0] = x;
            motion.pos[1] = y;
            motion.pos[2] = z;
            motion.yaw = yaw;
            motion.pitch = pitch;
            motion.javaRelativeAxes = next.relative & 7;
            QueueServerMotion(motion);
            // The reply is sent immediately and does not update the reported position used by
            // onUpdateWalkingPlayer, so the next tick still compares against the old values.
            correction.pose.yaw = yaw;
            correction.pose.pitch = pitch;
            if (!javaSession->SendCorrection(correction))
                return false;
            gotSpawn = true;
            initializedSent = true;
            state = State::InGame;
            if (initial)
                Log("java", "initial position acknowledged in dimension {} ({} columns received)",
                    javaWireDimension, chunksReceived.load());
            return true;
        }
        case 0x09: {
            const int slot = static_cast<int8_t>(in.U8());
            if (!in.ok)
                return false;
            if (slot >= 0 && slot < 9) {
                std::lock_guard lock(statusMutex);
                inventory.selected = slot;
            }
            return true;
        }
        case 0x04: {
            auto eid = in.Var();
            int slot = IsJava1122() ? static_cast<int>(in.Var()) : static_cast<int16_t>(in.U16());
            java::Slot item;
            if (!java::ReadSlot(in, item))
                return false;
            auto name = IsJava1122() ? java::v1122::ItemName(item.id, item.damage) : java::ItemName(item.id, item.damage);
            if (slot == 0)
                entities.SetHeld(eid, name, item.damage);
            else if (IsJava1122() && slot == 1) {
                entities.SetOffHand(eid, name, item.damage);
            } else if (slot >= (IsJava1122() ? 2 : 1) && slot <= (IsJava1122() ? 5 : 4)) {
                auto details = java::DescribeSlot(item);
                entities.SetArmor(eid, (IsJava1122() ? 5 : 4) - slot, name, details.color, !details.enchants.empty());
            }
            return true;
        }
        case 0x0a: {
            auto eid = in.Var();
            int x, y, z;
            in.Position(x, y, z);
            if (!in.ok || in.Remaining())
                return false;
            SetJavaSleeping(eid, true);
            const double bx = x + .5, by = y + .6875, bz = z + .5;
            if (eid == runtimeId) {
                ServerMotion m;
                m.poseChanged = true;
                m.teleport = true;
                m.pos[0] = bx;
                m.pos[1] = by;
                m.pos[2] = bz;
                QueueServerMotion(m);
                javaPosition = {bx, by, bz};
            } else {
                entity::Entity e;
                if (entities.Find(eid, e))
                    entities.MoveJava(eid, {bx, by, bz}, false, true, std::nullopt, std::nullopt, true);
            }
            return true;
        }
        case 0x0b: {
            auto eid = in.Var();
            auto action = in.U8();
            if (!in.ok)
                return false;
            if (action == 0)
                entities.Swing(eid);
            else if (action == 1) {
                if (eid == runtimeId)
                    NoteHurt();
                else
                    entities.Hurt(eid);
            } else if (action == 2)
                SetJavaSleeping(eid, false);
            return true;
        }
        case 0x0c: {
            auto eid = in.Var();
            auto uuid = java_session_detail::HexUuid(in.Raw(16));
            auto pos = EntityPosition(in, IsJava1122() || javaModern);
            float yaw = Angle(in.U8()), pitch = Angle(in.U8());
            auto item = (IsJava1122() || javaModern) ? -1 : static_cast<int16_t>(in.U16());
            std::vector<java::Metadata> meta;
            if (!javaModern && !ReadJavaEntityMetadata(in, eid, "minecraft:player", true, true, meta))
                return false;
            std::string name;
            int mode = -1;
            {
                std::lock_guard lock(tabMutex);
                for (auto& p : tabPlayers)
                    if (p.uuid == uuid) {
                        name = p.name;
                        p.uid = eid;
                        mode = p.javaGameMode;
                        break;
                    }
                if (!javaSkinRequests.contains(uuid)) {
                    java::Textures textures;
                    textures.slim = java::DefaultSlim(uuid);
                    QueueJavaSkin(uuid, textures);
                }
            }
            entities.AddPlayer(eid, eid, uuid, name, pos, pitch, yaw, yaw, 0, java::ItemName(item, 0), true);
            entities.SetJavaPlayerInfo(uuid, name, mode);
            entities.SetBoundingBox(eid, .6f, 1.8f);
            ApplyJavaMetadata(eid, meta);
            return true;
        }
        case 0x0d: {
            auto item = in.Var(), collector = in.Var();
            if (IsJava1122())
                in.Var(); // number of items collected
            if (in.ok)
                entities.Pickup(item, collector);
            return in.ok;
        }
        case 0x0e: {
            auto eid = in.Var();
            if (IsJava1122())
                in.Raw(16); // object UUID
            auto kind = in.U8();
            auto pos = EntityPosition(in, IsJava1122());
            float pitch = Angle(in.U8()), yaw = Angle(in.U8());
            int32_t data = static_cast<int32_t>(in.U32());
            glm::dvec3 velocity{0};
            if (IsJava1122() || data > 0)
                velocity = EntityVelocity(in);
            if (!in.ok)
                return false;
            auto type = ObjectType(kind, IsJava1122());
            if (!type.empty()) {
                int variant = kind == 10 ? data : 0;
                if (kind == 70) {
                    const uint32_t packed = static_cast<uint32_t>(data);
                    const auto raw = static_cast<uint16_t>(((packed & 0xfff) << 4) | ((packed >> 12) & 15));
                    variant = blockPalette.RuntimeId(JavaBlock(raw));
                }
                entities.AddEntity(eid, eid, type, pos, pitch, yaw, yaw, 0, 1, variant, 0, 0, true);
                if (kind == 1)
                    entities.SetBoundingBox(eid, 1.5f, .6f);
                else if (kind == 10)
                    entities.SetBoundingBox(eid, .98f, .7f);
                else if (kind == 71) {
                    entities.SetBoundingBox(eid, .75f, .75f);
                    entities.SetProperty(eid, "item_frame_direction", static_cast<float>(data));
                } else if (kind == 78)
                    entities.SetBoundingBox(eid, .5f, 1.975f);
                if ((IsJava1122() || data > 0) && kind != 71)
                    entities.SetMotion(eid, velocity);
            }
            return true;
        }
        case 0x0f: {
            auto eid = in.Var();
            if (IsJava1122())
                in.Raw(16);
            auto type = MobType(IsJava1122() ? static_cast<int>(in.Var()) : in.U8(), IsJava1122());
            auto pos = EntityPosition(in, IsJava1122());
            float yaw = Angle(in.U8()), pitch = Angle(in.U8()), head = Angle(in.U8());
            auto velocity = EntityVelocity(in);
            std::vector<java::Metadata> meta;
            if (!ReadJavaEntityMetadata(in, eid, type, false, true, meta))
                return false;
            if (!type.empty()) {
                entities.AddEntity(eid, eid, type, pos, pitch, yaw, head, 0, 1, 0, 0, 0, true);
                entities.SetMotion(eid, velocity);
                ApplyJavaMetadata(eid, meta);
            }
            return true;
        }
        case 0x10: {
            auto eid = in.Var();
            if (IsJava1122())
                in.Raw(16);
            auto motive = in.String(128);
            int x, y, z;
            in.Position(x, y, z);
            auto direction = in.U8();
            if (in.ok) {
                entities.AddEntity(eid, eid, "minecraft:painting", {x + .5, y + .5, z + .5}, 0,
                                   90.f * direction, 90.f * direction, 0, 1, 0, 0, 0);
                entities.SetPropertyText(eid, "painting_motive", motive);
                entities.SetProperty(eid, "painting_direction", static_cast<float>(direction));
            }
            return in.ok;
        }
        case 0x11: {
            auto eid = in.Var();
            auto pos = EntityPosition(in, IsJava1122());
            auto count = in.U16();
            if (in.ok)
                entities.AddEntity(eid, eid, "minecraft:xp_orb", pos, 0, 0, 0, 0, 1, count, 0, 0);
            return in.ok;
        }
        case 0x12: {
            auto eid = in.Var();
            double x = java::WireVelocity(in.U16()), y = java::WireVelocity(in.U16()),
                   z = java::WireVelocity(in.U16());
            if (!in.ok)
                return false;
            if (eid == runtimeId) {
                ServerMotion m;
                m.hasVelocity = true;
                m.javaVelocity = {x, y, z};
                QueueServerMotion(m);
            } else
                entities.SetMotion(eid, {x, y, z});
            return true;
        }
        case 0x13: {
            auto count = in.Var();
            if (count > in.Remaining())
                return false;
            for (uint32_t i = 0; i < count; i++) {
                const auto eid = in.Var();
                if (!in.ok)
                    return false;
                if (static_cast<int64_t>(eid) == ridingUid.load()) {
                    ridingUid = 0;
                    javaControlledVehicle = 0;
                }

                javaPassengers.erase(eid);
                if (IsJava1122() || javaModern) {
                    std::lock_guard lock(worldExtraMutex);
                    javaAttachedRockets.erase(eid);
                }
                entities.RemoveRuntime(eid);
            }
            return in.ok;
        }
        case 0x14: { // S14 base packet has no coordinates or rotation; do not reset the entity pose.
            in.Var();
            return in.ok && in.Remaining() == 0;
        }
        case 0x15:
        case 0x16:
        case 0x17: {
            auto eid = in.Var();
            double x = 0, y = 0, z = 0;
            float yaw = 0, pitch = 0;
            bool move = id != 0x16, look = id != 0x15;
            if (move) {
                const auto coordinate = [&] {
                    return (IsJava1122() || javaModern) ? java::v1122::RelativeCoordinate(in) : static_cast<int8_t>(in.U8()) / 32.0;
                };
                x = coordinate();
                y = coordinate();
                z = coordinate();
            }
            if (look) {
                yaw = Angle(in.U8());
                pitch = Angle(in.U8());
            }
            bool ground = in.U8() != 0;
            if (in.ok)
                entities.MoveJava(eid, {x, y, z}, true, move, look ? std::optional<float>(yaw) : std::nullopt,
                                  look ? std::optional<float>(pitch) : std::nullopt, ground);
            return in.ok;
        }
        case 0x18: {
            auto eid = in.Var();
            const auto pos = EntityPosition(in, IsJava1122());
            float yaw = Angle(in.U8()), pitch = Angle(in.U8());
            bool ground = in.U8() != 0;
            if (in.ok)
                entities.MoveJava(eid, pos, false, true, yaw, pitch, ground);
            return in.ok;
        }
        case 0x19: {
            auto eid = in.Var();
            float head = Angle(in.U8());
            if (in.ok)
                entities.RotateJavaHead(eid, head);
            return in.ok;
        }
        case 0x1a: {
            java::EntityStatus event;
            if (!java::ReadEntityStatus(in, event))
                return false;
            const auto eid = event.entity;
            const auto action = event.status;
            if (action == 2 || action == 3) {
                const bool self = eid == runtimeId;
                entity::Entity e;
                const bool known = !self && entities.Find(eid, e);
                // EntityLivingBase.handleStatusUpdate plays the player's sound at
                // the damaged entity, not at the attacker. An attack or arm swing
                // alone does not prove a hit and must never synthesize hurt audio.
                if (self || (known && e.isPlayer)) {
                    static thread_local std::mt19937 rng{std::random_device{}()};
                    std::uniform_real_distribution<float> random(0.f, 1.f);
                    SoundRequest sound;
                    sound.name = java::PlayerStatusSound(action);
                    sound.x = float(self ? javaPosition[0] : e.pos.x);
                    sound.y = float(self ? javaPosition[1] : e.pos.y);
                    sound.z = float(self ? javaPosition[2] : e.pos.z);
                    const float a = random(rng), b = random(rng);
                    sound.pitch = java::LivingDamagePitch(a, b);
                    sound.serverInitiated = true;
                    PushSound(std::move(sound));
                }
                if (action == 2) {
                    if (self)
                        NoteHurt();
                    else
                        entities.Hurt(eid);
                } else
                    entities.Die(eid);
            } else if (action == 9 && eid == runtimeId)
                serverStoppedUsingItem = true;
            return true;
        }
        case 0x1b: {
            auto eid = static_cast<int32_t>(in.U32()), vehicle = static_cast<int32_t>(in.U32());
            bool leash = in.U8() != 0;
            if (!in.ok)
                return false;
            if (leash)
                return true;
            entity::Entity mount;
            const bool known = vehicle >= 0 && entities.Find(static_cast<uint64_t>(vehicle), mount);
            if (static_cast<uint64_t>(static_cast<uint32_t>(eid)) == runtimeId) {
                const int64_t old = ridingUid.load();
                if (known) {
                    ridingUid = vehicle;
                    if (!old) {
                        std::lock_guard lock(statusMutex);
                        titleText.SetAction("Press LSHIFT to dismount", TitleText::Clock::now());
                    }
                } else if (old) {
                    // Dismounting places the rider on top of the old vehicle.
                    ridingUid = 0;
                    entity::Entity previous;
                    if (entities.FindUnique(old, previous)) {
                        ServerMotion m;
                        m.poseChanged = true;
                        m.teleport = true;
                        m.hasRotation = true;
                        m.javaRelativeAxes = 7;
                        float height = previous.boxHeight;
                        if (height <= 0)
                            height = previous.type == "minecraft:horse"      ? 1.6f
                                     : previous.type == "minecraft:pig"      ? .9f
                                     : previous.type == "minecraft:boat"     ? .6f
                                     : previous.type == "minecraft:minecart" ? .7f
                                                                             : 1.f;
                        m.pos[0] = previous.pos.x;
                        m.pos[1] = previous.pos.y + height;
                        m.pos[2] = previous.pos.z;
                        m.yaw = pose.yaw;
                        m.pitch = pose.pitch;
                        QueueServerMotion(m);
                        javaPosition = {m.pos[0], m.pos[1], m.pos[2]};
                    }
                }
            }
            entities.SetVehicle(eid, known ? vehicle : 0);
            return true;
        }
        case 0x1c: {
            auto eid = in.Var();
            std::vector<java::Metadata> meta;
            entity::Entity e;
            const bool known = entities.Find(eid, e);
            const bool player = eid == runtimeId || (known && e.isPlayer);
            if (!ReadJavaEntityMetadata(in, eid, known ? std::string_view(e.type) : std::string_view{},
                                        player, player || (known && !e.isItem), meta))
                return false;
            ApplyJavaMetadata(eid, meta);
            return true;
        }
        case 0x1d: {
            auto eid = in.Var();
            auto effect = in.U8();
            const int amp = static_cast<int8_t>(in.U8());
            const auto duration = static_cast<int32_t>(in.Var());
            const auto effectFlags = in.U8();
            bool particles = IsJava1122() ? (effectFlags & 2) != 0 : effectFlags != 0;
            if (!in.ok)
                return false;
            if (eid == runtimeId) {
                std::lock_guard lock(statusMutex);
                std::erase_if(activeEffects, [&](const auto& e) { return e.id == effect; });
                activeEffects.push_back(
                    {effect, amp, duration, static_cast<uint64_t>(authTick), false, particles});
            }
            return true;
        }
        case 0x1e: {
            auto eid = in.Var();
            auto effect = in.U8();
            if (in.ok && eid == runtimeId) {
                std::lock_guard lock(statusMutex);
                std::erase_if(activeEffects, [&](const auto& e) { return e.id == effect; });
            }
            return in.ok;
        }
        case 0x1f: {
            float progress = in.F32();
            auto level = static_cast<int32_t>(in.Var());
            in.Var();
            if (!in.ok)
                return false;
            if (!std::isfinite(progress))
                progress = 0;
            std::lock_guard lock(statusMutex);
            vitals.level = level;
            vitals.xpProgress = progress;
            return true;
        }
        case 0x20: {
            auto eid = in.Var();
            auto count = javaModern ? in.Var() : in.U32();
            if (!in.ok || count > in.Remaining() / 10)
                return false;
            for (uint32_t i = 0; i < count; i++) {
                auto name = in.String(javaModern ? 32767 * 4 : 64 * 4);
                if (javaModern) {
                    if (name == "minecraft:generic.movement_speed")
                        name = "generic.movementSpeed";
                    else if (name == "minecraft:generic.max_health")
                        name = "generic.maxHealth";
                }

                double base = in.F64();
                auto n = in.Var();
                if (!in.ok || n > in.Remaining() / 25)
                    return false;
                std::array<double, 3> sum{};
                double mult = 1, sprintMult = 1;
                for (uint32_t j = 0; j < n; j++) {
                    auto uuid = java_session_detail::HexUuid(in.Raw(16));
                    double amount = in.F64();
                    auto op = in.U8();
                    if (!in.ok || op > 2)
                        return false; // AttributeModifier rejects other operations.
                    if (eid == runtimeId && name == "generic.movementSpeed" &&
                        uuid == "662a6b8d-da3e-4c1c-8813-96ea6097278d" && op == 2) {
                        sprintMult = 1 + amount;
                        continue;
                    }
                    if (op == 2)
                        mult *= 1 + amount;
                    else
                        sum[op] += amount;
                }
                double value = java::AttributeValue(base, sum, mult);
                if (!std::isfinite(value))
                    continue;
                if (eid == runtimeId && name == "generic.movementSpeed") {
                    std::lock_guard lock(attrMutex);
                    if (std::isfinite(sprintMult)) {
                        javaMovementAttribute = {value, sprintMult};
                        ownAttributes["minecraft:movement"] =
                            static_cast<float>(std::clamp(value, 0.0, 1024.0));
                    }
                } else if (javaModern && eid == runtimeId && name == "minecraft:generic.attack_speed") {
                    std::lock_guard lock(attrMutex);
                    javaAttack1201.speed = std::clamp(value, 0.0, 1024.0);
                } else if (IsJava1122() && eid == runtimeId && name == "generic.attackSpeed") {
                    std::lock_guard lock(attrMutex);
                    javaAttackCooldown.speed = std::clamp(value, 0.0, 1024.0);
                } else if (eid == runtimeId && name == "generic.maxHealth") {
                    std::lock_guard lock(statusMutex);
                    vitals.maxHealth = static_cast<float>(std::clamp(value, 1.0, 1024.0));
                } else if (name == "generic.maxHealth")
                    entities.SetAttribute(eid, "minecraft:health", 0,
                                          static_cast<float>(std::clamp(value, 1.0, 1024.0)),
                                          static_cast<float>(std::clamp(value, 1.0, 1024.0)));
            }
            return in.ok;
        }
        case 0x21: {
            int x = static_cast<int32_t>(in.U32()), z = static_cast<int32_t>(in.U32());
            bool full = in.U8() != 0;
            uint16_t mask = in.U16();
            auto data = in.Array();
            if (!in.ok)
                return false;
            if (!SaneColumn(x, z))
                return true;
            if (full && mask == 0) {
                netLevel.RemoveChunk(x, z);
                blockEntities.RemoveChunk(x, z);
                RefreshJavaColumnBorder(x, z);
                return true;
            } // doPreChunk(x, z, false)
            // Chunk.fillChunk reads only the bytes it needs; a short array fails in the
            // scheduled task without closing the connection.
            const auto expected = java::ColumnBytes(mask, javaSkyLight, full);
            if (data.size() < expected) {
                Log("java", "ignored short chunk {},{} ({} of {} bytes)", x, z, data.size(), expected);
                return true;
            }
            java::Reader col{data.first(expected)};
            JavaColumn(col, x, z, mask, javaSkyLight, full);
            return true;
        }
        case 0x22: {
            int cx = static_cast<int32_t>(in.U32()), cz = static_cast<int32_t>(in.U32());
            uint32_t n = in.Var();
            if (!in.ok || n > in.Remaining() / 3)
                return false;
            if (!SaneColumn(cx, cz)) {
                in.Raw(in.Remaining());
                return true;
            }
            for (uint32_t i = 0; i < n; i++) {
                auto pos = in.U16();
                auto block = in.Var();
                if (!in.ok)
                    return false;
                if (block <= 65535)
                    SetJavaWorldBlock(cx * 16 + (pos >> 12), (pos & 255), cz * 16 + ((pos >> 8) & 15),
                                      static_cast<uint16_t>(block));
            }
            return true;
        }
        case 0x23: {
            int x, y, z;
            in.Position(x, y, z);
            auto b = in.Var();
            if (!in.ok)
                return false;
            if (b <= 65535)
                SetJavaWorldBlock(x, y, z, static_cast<uint16_t>(b));
            return true;
        }
        case 0x24: {
            java::BlockAction action;
            if (!java::ReadBlockAction(in, action))
                return false;
            if (!javaModern && (action.y < 0 || action.y > 255))
                return true;
            if (action.ChestLid())
                blockEntities.SetLidOpen(action.x, action.y, action.z, action.value > 0);
            if (action.block == 25 && action.value < 25) {
                static constexpr const char* instruments[] = {"note.harp", "note.bd", "note.snare",
                                                              "note.hat", "note.bass"};
                SoundRequest r;
                r.name = instruments[std::min<size_t>(action.action, 4)];
                r.x = action.x + .5f;
                r.y = action.y + .5f;
                r.z = action.z + .5f;
                r.volume = 3;
                r.pitch = std::pow(2.f, (int(action.value) - 12) / 12.f);
                r.serverInitiated = true;
                PushSound(std::move(r));
                java::ParticleBurst burst;
                burst.id = 23;
                burst.position = {action.x + .5f, action.y + 1.2f, action.z + .5f};
                burst.offset[0] = action.value / 24.f;
                burst.speed = 1;
                ParticleEvent event;
                event.javaBurst = burst;
                PushParticle(std::move(event));
            }
            return true;
        }
        case 0x25: {
            java::BlockBreakAnimation animation;
            if (!java::ReadBreakAnimation(in, animation))
                return false;
            if (animation.entity == runtimeId)
                return true;
            std::lock_guard lock(crackMutex);
            std::erase_if(crackStates,
                          [&](const CrackState& c) { return c.javaBreaker == animation.entity; });
            const int bottom = javaModern ? javaDimension.bottom * 16 : 0;
            const int top = javaModern ? bottom + javaDimension.sections * 16 : 256;
            if (!animation.Clear() && animation.y >= bottom && animation.y < top && crackStates.size() < 1024) {
                CrackState c{};
                c.x = animation.x;
                c.y = animation.y;
                c.z = animation.z;
                c.javaBreaker = animation.entity;
                c.javaStage = animation.stage;
                c.since = std::chrono::steady_clock::now();
                crackStates.push_back(c);
            }
            return true;
        }
        case 0x26: {
            bool sky = in.U8() != 0;
            uint32_t n = in.Var();
            if (!in.ok || n > in.Remaining() / 10)
                return false;
            std::vector<java::ChunkColumn> cols(n);
            for (auto& c : cols) {
                c.x = static_cast<int32_t>(in.U32());
                c.z = static_cast<int32_t>(in.U32());
                c.mask = in.U16();
            }
            size_t expected = 0;
            for (auto& c : cols) {
                if (!SaneColumn(c.x, c.z))
                    return false;
                expected += java::ColumnBytes(c.mask, sky, true);
            }
            if (!in.ok || in.Remaining() != expected)
                return false;
            for (auto& c : cols)
                if (!JavaColumn(in, c.x, c.z, c.mask, sky, true))
                    return false;
            return in.ok && in.Remaining() == 0;
        }
        case 0x27: { // S27: Explosion.doExplosionB(true) clears the listed cells, then the motion is added.
            const double x = javaModern ? in.F64() : in.F32();
            const double y = javaModern ? in.F64() : in.F32();
            const double z = javaModern ? in.F64() : in.F32();
            const float radius = in.F32();
            const auto n = javaModern ? in.Var() : in.U32();
            if (!in.ok || in.Remaining() < 12 || n > (in.Remaining() - 12) / 3)
                return false;
            const bool finite = std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
                                std::abs(x) < 3.0e7f && std::abs(y) < 3.0e7f && std::abs(z) < 3.0e7f;
            const int bx = finite ? static_cast<int>(javaModern ? std::floor(x) : x) : 0;
            const int by = finite ? static_cast<int>(javaModern ? std::floor(y) : y) : 0;
            const int bz = finite ? static_cast<int>(javaModern ? std::floor(z) : z) : 0;

            for (uint32_t i = 0; i < n; i++) {
                int dx = static_cast<int8_t>(in.U8()), dy = static_cast<int8_t>(in.U8()),
                    dz = static_cast<int8_t>(in.U8());
                if (finite)
                    SetJavaWorldBlock(bx + dx, by + dy, bz + dz, 0);
            }
            ServerMotion motion;
            motion.hasVelocity = true;
            motion.javaAddVelocity = true;
            bool valid = true;
            for (auto& v : motion.javaVelocity) {
                v = in.F32();
                valid &= std::isfinite(v);
            }
            if (!in.ok)
                return false;
            if (valid)
                QueueServerMotion(motion);
            if (finite) {
                SoundRequest boom;
                boom.name = "random.explode";
                boom.x = x;
                boom.y = y;
                boom.z = z;
                boom.volume = 4;
                boom.pitch = .7f;
                boom.serverInitiated = true;
                PushSound(std::move(boom));
                java::ParticleBurst burst;
                burst.id = (radius >= 2 && std::isfinite(radius)) ? 2 : 1;
                burst.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                burst.count = 1;
                ParticleEvent event;
                event.javaBurst = burst;
                PushParticle(std::move(event));
            }
            return true;
        }
        case 0x28: {
            java::WorldEffect effect;
            if (!java::ReadWorldEffect(in, effect))
                return false;
            auto sound = [&](const char* name, float volume = 1, float pitch = 1) {
                SoundRequest r;
                r.name = name;
                r.x = effect.x + .5f;
                r.y = effect.y + .5f;
                r.z = effect.z + .5f;
                r.volume = volume;
                r.pitch = pitch;
                r.global = effect.global;
                r.serverInitiated = true;
                r.bypassListenerRangeCheck = effect.global;
                PushSound(std::move(r));
            };
            auto particle = [&](uint32_t id, uint32_t count, float spread) {
                ParticleEvent e;
                java::ParticleBurst p;
                p.id = id;
                p.position = {effect.x + .5f, effect.y + .5f, effect.z + .5f};
                p.offset = {spread, spread, spread};
                p.count = count;
                p.speed = .1f;
                e.javaBurst = p;
                PushParticle(std::move(e));
            };
            switch (effect.id) {
            case 1000:
                sound("random.click");
                break;
            case 1001:
                sound("random.click", 1, 1.2f);
                break;
            case 1002:
                sound("random.bow");
                break;
            case 1003:
                sound("random.door_open");
                break;
            case 1004:
                sound("random.fizz", .5f);
                break;
            case 1006:
                sound("random.door_close");
                break;
            case 1007:
                sound("mob.ghast.charge");
                break;
            case 1008:
                sound("mob.ghast.fireball");
                break;
            case 1009:
                sound("mob.ghast.fireball");
                break;
            case 1010:
                sound("mob.zombie.wood");
                break;
            case 1011:
                sound("mob.zombie.metal");
                break;
            case 1012:
                sound("mob.zombie.woodbreak");
                break;
            case 1014:
                sound("mob.wither.shoot");
                break;
            case 1015:
                sound("mob.bat.takeoff");
                break;
            case 1020:
                sound("random.anvil_break");
                break;
            case 1021:
                sound("random.anvil_use");
                break;
            case 1022:
                sound("random.anvil_land");
                break;
            case 2000:
                particle(11, 10, .2f);
                break;
            case 2001: {
                auto runtime = blockPalette.RuntimeId(JavaBlock(effect.BreakState()));
                ParticleEvent e;
                e.event = 2001;
                e.x = effect.x;
                e.y = effect.y;
                e.z = effect.z;
                e.data = runtime;
                PushParticle(std::move(e));
                SoundRequest r;
                r.kind = SoundRequest::Kind::Level;
                r.name = "break";
                r.x = effect.x + .5f;
                r.y = effect.y + .5f;
                r.z = effect.z + .5f;
                r.extra = runtime;
                PushSound(std::move(r));
                break;
            }
            case 2002:
                sound("random.glass");
                particle(15, 32, .3f);
                break;
            case 2003:
                particle(24, 40, .5f);
                break;
            case 2004:
                particle(11, 20, .4f);
                particle(26, 20, .4f);
                break;
            case 2005:
                particle(21, 15, .5f);
                break;
            default:
                break;
            }
            return true;
        }
        case 0x29: {
            java::NamedSound sound;
            if (!java::ReadNamedSound(in, sound, IsJava1122()))
                return false;
            if (!std::isfinite(sound.volume) || sound.volume <= 0)
                return true;
            SoundRequest r;
            r.name = std::move(sound.name);
            r.x = float(sound.x);
            r.y = float(sound.y);
            r.z = float(sound.z);
            r.volume = sound.volume;
            r.pitch = sound.pitch;
            r.serverInitiated = true;
            PushSound(std::move(r));
            return true;
        }
        case 0x2a: {
            java::ParticleBurst burst;
            if (!java::ReadParticleBurst(in, burst, IsJava1122()))
                return false;
            if (!burst.Finite() || !burst.SpawnCount())
                return true;
            ParticleEvent event;
            if (burst.IsBlock())
                event.data = JavaBlock(burst.BlockState());
            event.javaBurst = burst;
            PushParticle(std::move(event));
            return true;
        }
        case 0x2b: {
            auto reason = in.U8();
            float value = in.F32();
            if (!in.ok)
                return false;
            // NetHandlerPlayClient.handleChangeGameState.
            if (reason == 0)
                PushJavaChat(java::ReadRichChat(R"({"translate":"tile.bed.notValid"})"));
            else if (reason == 1)
                rainTarget = 1;
            else if (reason == 2)
                rainTarget = 0; // 1: WorldInfo.setRaining(true), 2: false
            else if (reason == 3) {
                const int m = std::isfinite(value) ? static_cast<int>(std::floor(value + 0.5f)) : 0;
                JavaApplyGameType(m == 3 ? 6 : (m >= 0 && m <= 2 ? m : 0));
            } // MathHelper.floor_float(f + 0.5F)
            else if (reason == 4)
                creditsRequested = true; // GuiWinGame; C16 PERFORM_RESPAWN when it closes.
            else if (reason == 6) {
                SoundRequest r;
                r.name = "random.successful_hit";
                r.x = float(javaPosition[0]);
                r.y = float(javaPosition[1] + 1.62);
                r.z = float(javaPosition[2]);
                r.volume = .18f;
                r.pitch = .45f;
                r.serverInitiated = true;
                PushSound(std::move(r));
            } else if (reason == 7 && std::isfinite(value))
                rainTarget = std::clamp(value, 0.f, 1.f);
            else if (reason == 8 && std::isfinite(value))
                thunderTarget = std::clamp(value, 0.f, 1.f);
            else if (reason == 10) {
                SoundRequest r;
                r.name = "mob.guardian.curse";
                r.x = float(javaPosition[0]);
                r.y = float(javaPosition[1]);
                r.z = float(javaPosition[2]);
                r.volume = 1;
                r.pitch = 1;
                r.serverInitiated = true;
                PushSound(std::move(r));
            }
            return true;
        }
        case 0x2c: {
            auto eid = in.Var();
            auto kind = in.U8();
            auto pos = EntityPosition(in, IsJava1122());
            if (!in.ok || in.Remaining())
                return false;
            if (kind == 1) {
                if (javaLightning.size() >= 128) {
                    entities.RemoveRuntime(javaLightning.begin()->first);
                    javaLightning.erase(javaLightning.begin());
                }
                entities.AddEntity(eid, eid, "minecraft:lightning_bolt", pos, 0, 0, 0, 0, 1, 0, 0, 0, true);
                javaLightning[eid] = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
                SoundRequest thunder;
                thunder.name = "ambient.weather.thunder";
                thunder.x = float(pos.x);
                thunder.y = float(pos.y);
                thunder.z = float(pos.z);
                thunder.volume = 8;
                thunder.serverInitiated = true;
                PushSound(thunder);
                thunder.name = "random.explode";
                thunder.volume = 2;
                PushSound(thunder);
            }
            return true;
        }
        case 0x2d:
        case 0x2e:
        case 0x2f:
        case 0x30:
        case 0x31:
        case 0x32:
            return JavaWindowPacket(id, in);
        case 0x33: {
            java::SignUpdate sign;
            if (!java::ReadSignUpdate(in, sign))
                return false;
            std::string text;
            for (size_t i = 0; i < sign.lines.size(); ++i) {
                if (i)
                    text += '\n';
                text += Chat(sign.lines[i]);
            }
            auto nbt = json::Value::MakeObject();
            nbt.Set("id", json::Value("Sign"));
            nbt.Set("Text", json::Value(std::move(text)));
            blockEntities.Set(sign.x, sign.y, sign.z, nbt);
            return true;
        }
        case 0x34: {
            java::MapPatch patch;
            bool iconsChanged = true;
            const bool decoded = javaModern ? java::v763::ReadMap(in, patch, iconsChanged)
                                            : java::ReadMapPatch(in, patch, IsJava1122());
            if (!decoded) {
                if (!in.ok)
                    return false;
                in.Raw(in.Remaining());
                return in.ok;
            }
            std::lock_guard lock(worldExtraMutex);
            if (maps.size() >= 256 && !maps.contains(patch.id))
                maps.erase(maps.begin());
            auto& m = maps[patch.id];
            m.javaScale = patch.scale;
            if (iconsChanged)
                m.javaIcons = std::move(patch.icons);

            if (patch.width) {
                if (m.pixels.empty())
                    m.pixels.resize(16384);
                for (int yy = 0; yy < patch.height; yy++)
                    for (int xx = 0; xx < patch.width; xx++) {
                        const int x = patch.x + xx;
                        const int y = patch.y + yy;
                        const auto code = patch.pixels[yy * patch.width + xx];
                        m.pixels[y * 128 + x] = javaModern ? java::v763::MapPixel(code)
                                                          : java::MapArgb(code, x, y);
                    }
            }
            ++m.revision;
            return true;
        }
        case 0x35: {
            int x, y, z;
            in.Position(x, y, z);
            auto action = in.U8();
            json::Value nbt;
            if (!java::ReadJavaNbt(in, nbt) || in.Remaining())
                return false;
            if (y < 0 || y > 255)
                return true;
            if (nbt.IsNull()) {
                blockEntities.Remove(x, y, z);
                return true;
            }
            if (!nbt.Has("id")) {
                static constexpr const char* ids[] = {"",      "MobSpawner", "Control", "Beacon",
                                                      "Skull", "FlowerPot",  "Banner"};
                if (action < 7)
                    nbt.Set("id", json::Value(ids[action]));
            }
            if (action == 4) {
                if (const auto* rotation = nbt.Find("Rot"))
                    nbt.Set("Rotation",
                            json::Value(double(static_cast<int>(rotation->NumberOr(0)) & 15) * 22.5));
                static constexpr const char* names[] = {
                    "minecraft:skeleton_skull", "minecraft:wither_skeleton_skull", "minecraft:zombie_head",
                    "minecraft:player_head", "minecraft:creeper_head"};
                const auto* kind = nbt.Find("SkullType");
                const int type = kind ? static_cast<int>(kind->NumberOr(0)) : 0;
                if (auto raw = netLevel.GetJavaBlock(x, y, z);
                    raw && (*raw >> 4) == 144 && type >= 0 && type < 5) {
                    auto& palette = blockPalette;
                    const int face = std::clamp(int(*raw & 7), 1, 5);
                    if (auto hash = palette.FindHashMatching(names[type],
                                                             {{"facing_direction", std::to_string(face)}}))
                        netLevel.SetJavaAppearance(x, y, z, palette.Intern(hash));
                }
            }
            blockEntities.Set(x, y, z, nbt);
            return true;
        }
        case 0x36: {
            int x, y, z;
            in.Position(x, y, z);
            if (!in.ok || in.Remaining())
                return false;
            if (y >= 0 && y < 256)
                QueueSignEditor(x, y, z, true);
            return true;
        }
        case 0x37: {
            in.Raw(in.Remaining());
            return in.ok;
        }
        case 0x38: {
            auto action = in.Var(), count = in.Var();
            if (!in.ok || action > 4 || count > in.Remaining() / 16)
                return false;
            std::lock_guard lock(tabMutex);
            for (uint32_t i = 0; i < count; i++) {
                auto uuid = java_session_detail::HexUuid(in.Raw(16));
                auto found = std::find_if(tabPlayers.begin(), tabPlayers.end(),
                                          [&](const auto& p) { return p.uuid == uuid; });
                if (action == 0) {
                    auto name = in.String(16 * 4);
                    auto n = in.Var();
                    if (!in.ok || n > in.Remaining() / 3)
                        return false;
                    java::Textures textures;
                    textures.slim = java::DefaultSlim(uuid);
                    for (uint32_t j = 0; j < n; j++) {
                        auto property = in.String();
                        auto value = in.String();
                        if (in.U8())
                            in.String();
                        if (property == "textures")
                            textures = java::ParseTextures(value, uuid);
                    }
                    int mode = static_cast<int>(in.Var());
                    int latency = static_cast<int32_t>(in.Var());
                    std::optional<std::string> display;
                    if (in.U8())
                        display = Chat(in.String());
                    if (!in.ok)
                        return false;
                    if (found == tabPlayers.end()) {
                        TabPlayer p;
                        p.uuid = uuid;
                        p.name = name;
                        p.javaGameMode = mode;
                        p.javaLatency = latency;
                        p.javaDisplayName = display;
                        tabPlayers.push_back(std::move(p));
                    } else {
                        found->name = name;
                        found->javaGameMode = mode;
                        found->javaLatency = latency;
                        found->javaDisplayName = display;
                    }
                    entities.SetJavaPlayerInfo(uuid, name, mode);
                    if (uuid == playerUuid && textures.Empty() && javaOwnTextures)
                        textures = *javaOwnTextures;
                    QueueJavaSkin(uuid, textures);
                } else if (action == 1) {
                    int mode = static_cast<int>(in.Var());
                    if (found != tabPlayers.end()) {
                        found->javaGameMode = mode;
                        entities.SetJavaPlayerInfo(uuid, found->name, mode);
                    }
                } else if (action == 2) {
                    auto latency = static_cast<int32_t>(in.Var());
                    if (found != tabPlayers.end())
                        found->javaLatency = latency;
                } else if (action == 3) {
                    std::optional<std::string> display;
                    if (in.U8())
                        display = Chat(in.String());
                    if (found != tabPlayers.end())
                        found->javaDisplayName = std::move(display);
                } else if (found != tabPlayers.end())
                    tabPlayers.erase(found);
                if (!in.ok)
                    return false;
            }
            return true;
        }
        case 0x39: {
            uint8_t f = in.U8();
            float fly = in.F32(), walk = in.F32();
            if (!in.ok)
                return false;
            javaInvulnerable = (f & 1) != 0;
            isFlying = (f & 2) != 0;
            mayFly = (f & 4) != 0;
            instabuild = (f & 8) != 0;
            if (std::isfinite(fly))
                flySpeed = fly;
            if (std::isfinite(walk))
                walkSpeed = walk;
            ++abilitiesSeq;
            return true;
        }
        case 0x3a: {
            std::vector<std::string> values;
            if (!java::ReadStringList(in, values))
                return false;
            std::lock_guard lock(worldExtraMutex);
            if (javaCompletionPending) {
                javaCompletion = std::pair{std::move(*javaCompletionPending), std::move(values)};
                javaCompletionPending.reset();
            }
            return true;
        }
        case 0x3b: {
            auto name = in.String(javaModern ? 32767 * 4 : 16 * 4);
            auto mode = in.U8();
            std::string display;
            if (mode == 0 || mode == 2) {
                if (javaModern) {
                    display = java::ChatText(in.String());
                    in.Var();
                } else {
                    display = in.String(32 * 4);
                    in.String(16 * 4);
                }
            }
            if (!in.ok)
                return false;
            std::lock_guard lock(serverUiMutex);
            const bool exists = objectives.contains(name);
            if (mode == 1 && exists) {
                objectives.erase(name);
                std::erase_if(scoreValues, [&](const auto& p) { return p.first.objective == name; });
                if (sidebarObjective == name)
                    sidebarObjective.clear();
                for (auto& slot : javaDisplayObjectives)
                    if (slot == name)
                        slot.clear();
            } else if (mode == 0 && !exists)
                objectives[name] = {name, display, 1};
            else if (mode == 2 && exists)
                objectives[name].display = display;
            scoreboardCache.Invalidate();
            return true;
        }
        case 0x3c: {
            auto name = in.String();
            auto action = in.Var();
            auto objective = in.String(javaModern ? 32767 * 4 : 64);
            int32_t score = 0;
            if (action == 0)
                score = static_cast<int32_t>(in.Var());
            else if (action != 1)
                return false;
            if (!in.ok)
                return false;
            std::lock_guard lock(serverUiMutex);
            auto [it, inserted] =
                javaScoreIds.try_emplace(name, static_cast<int64_t>(javaScoreIds.size() + 1));
            if (action == 0)
                scoreValues[{objective, it->second}] = {name, score, 0};
            else
                std::erase_if(scoreValues, [&](const auto& p) {
                    return p.first.id == it->second && (objective.empty() || p.first.objective == objective);
                });
            scoreboardCache.Invalidate();
            return true;
        }
        case 0x3d: {
            auto slot = in.U8();
            auto name = in.String(javaModern ? 32767 * 4 : 16 * 4);
            if (!in.ok)
                return false;
            if (slot >= javaDisplayObjectives.size())
                return true;
            std::lock_guard lock(serverUiMutex);
            javaDisplayObjectives[slot] = objectives.contains(name) ? name : std::string{};
            sidebarObjective = javaDisplayObjectives[1];
            scoreboardCache.Invalidate();
            return true;
        }
        case 0x3e: {
            java::TeamUpdate update;
            std::string_view reason;
            const auto bytes = in.Remaining();
            if (!java::ConsumeTeamPacket(in, update, reason, IsJava1122())) {
                // This packet is independently framed; an invalid cosmetic update must
                // not disconnect the player or corrupt subsequent movement packets.
                const auto now = std::chrono::steady_clock::now();
                if (javaTeamWarningAt.time_since_epoch().count() == 0 ||
                    now - javaTeamWarningAt >= std::chrono::seconds(5)) {
                    Log("java", "ignored scoreboard team update (0x3e, {} bytes): {}", bytes, reason);
                    javaTeamWarningAt = now;
                }
                return in.ok;
            }
            std::lock_guard lock(serverUiMutex);
            javaTeams.Apply(update);
            scoreboardCache.Invalidate();
            return true;
        }
        case 0x3f: {
            auto channel = in.String(80);
            if (!in.ok)
                return false;
            if (channel == "MC|Brand" || channel == "REGISTER" || channel == "UNREGISTER") {
                std::lock_guard lock(worldExtraMutex);
                return javaPlugins.Read(channel, in);
            }
            if (channel == "MC|TrList" || channel == "MC|BOpen")
                return JavaCustomPayload(channel, in);
            auto data = in.Raw(in.Remaining());
            if (channel.starts_with("perlin:")) {
                std::lock_guard lock(scriptMutex);
                scriptMessages.Push(
                    channel, std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
            }
            // Unknown extension channels have no vanilla consumer and must not terminate the session.
            return in.ok;
        }
        case 0x43: {
            auto target = in.Var();
            if (!in.ok || in.Remaining())
                return false;
            if (target == runtimeId) {
                javaCameraEntity = 0;
                return true;
            }
            entity::Entity e;
            if (entities.Find(target, e))
                javaCameraEntity = target;
            return true;
        }
        case 0x44: {
            std::lock_guard lock(worldExtraMutex);
            return javaBorder.Read(in, java::WorldBorder::Clock::now());
        }
        case 0x45: {
            auto action = in.Var();
            if (IsJava1122() && action == 2) {
                auto message = Chat(in.String());
                if (!java::v1122::Complete(in)) return false;
                std::lock_guard lock(statusMutex);
                titleText.SetAction(std::move(message), TitleText::Clock::now());
                return true;
            }
            if (IsJava1122() && action > 2) --action;
            std::string text;
            int a = 0, b = 0, c = 0;
            if (action < 2)
                text = Chat(in.String());
            else if (action == 2) {
                a = static_cast<int32_t>(in.U32());
                b = static_cast<int32_t>(in.U32());
                c = static_cast<int32_t>(in.U32());
            } else if (action > 4)
                return false;
            if (!in.ok)
                return false;
            std::lock_guard lock(statusMutex);
            auto now = TitleText::Clock::now();
            if (action == 0)
                titleText.SetTitle(text, now);
            else if (action == 1)
                titleText.SetSubtitle(text, now);
            else if (action == 2)
                titleText.Durations(a, b, c, now);
            else if (action == 3)
                titleText.Clear(now);
            else
                titleText.Reset(now);
            return true;
        }
        case 0x47: {
            auto header = Chat(in.String());
            auto footer = Chat(in.String());
            if (!in.ok || in.Remaining())
                return false;
            std::lock_guard lock(tabMutex);
            javaTabHeader = std::move(header);
            javaTabFooter = std::move(footer);
            return true;
        }
        case 0x48: { // NetHandlerPlayClient.handleResourcePack.
            auto url = in.String(32767 * 4);
            auto hash = in.String(40 * 4);
            if (!in.ok)
                return false;
            JavaResourcePack(url, hash);
            return true;
        }
        case 0x40: {
            auto reason = Chat(in.String());
            if (!in.ok)
                return false;
            SetDisconnectInfo(-1, reason, false);
            FailConnect(reason);
            JavaTransport()->Close();
            return true;
        }
        case 0x41: {
            auto difficulty = in.U8();
            if (!in.ok)
                return false;
            std::lock_guard lock(worldMutex);
            world.difficulty = std::clamp<int>(difficulty, 0, 3);
            return true;
        }
        case 0x42: {
            java::CombatEvent combat;
            if (!combat.Read(in))
                return false;
            if (combat.action == 2 && combat.player == runtimeId) {
                std::lock_guard lock(deathMutex);
                deathCause = Chat(combat.message);
            }
            std::lock_guard lock(worldExtraMutex);
            javaCombat = std::move(combat);
            return true;
        }
        case 0x49: {
            auto eid = in.Var();
            json::Value nbt;
            if (!java::ReadJavaNbt(in, nbt) || in.Remaining())
                return false;
            if (nbt.IsObject()) {
                auto text = nbt.Dump();
                if (text.size() <= 65536)
                    entities.SetPropertyText(eid, "java:nbt", text);
                if (auto* name = nbt.Find("CustomName"); name && name->IsString())
                    entities.SetNameTag(eid, name->string);
                if (auto* health = nbt.Find("Health"); health && health->IsNumber() &&
                                                       std::isfinite(health->number) && health->number >= 0 &&
                                                       health->number <= 1e6) {
                    if (eid == runtimeId) {
                        std::lock_guard lock(statusMutex);
                        vitals.health = float(health->number);
                    } else
                        entities.SetHealth(eid, float(health->number));
                }
                if (auto* visible = nbt.Find("CustomNameVisible"); visible && visible->IsNumber())
                    entities.SetAlwaysShowNameTag(eid, visible->number != 0);
                if (auto* fuse = nbt.Find("Fuse");
                    fuse && fuse->IsNumber() && fuse->number >= 0 && fuse->number <= 32767)
                    entities.SetFuseLength(eid, int(fuse->number));
            }
            return true;
        }
        default:
            return false;
        }
    }
}
