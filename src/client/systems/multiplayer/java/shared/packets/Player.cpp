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

    bool java::PlayPackets::DecodePlayer(uint32_t id, java::Reader& in) {
        auto& loading = game.loadProgress;
        auto& protocol = game.javaSession;
        auto& world = game.worldState;
        auto& play = game.javaPlay;
        auto& entities = game.entities;

        switch (id) {
        case 0x00: {
            java::Writer p;
            p.Var(in.Var());
            return in.ok && Send(0, p);
        }
        case 0x01: { // Join Game
            const auto eid = in.U32();
            auto mode = in.U8();
            int dim = game.IsJava1122() ? std::bit_cast<int32_t>(in.U32()) : static_cast<int8_t>(in.U8());
            int difficulty = in.U8();
            in.U8();
            auto type = in.String(64);
            in.U8();
            if (!in.ok)
                return false;
            return JoinWorld(eid, mode, dim, difficulty, type == "flat");
        }
        case 0x02: {
            auto text = java::ReadRichChat(in.String());
            uint8_t where = in.U8();
            if (in.ok) {
                if (where == 2) {
                    std::lock_guard lock(game.statusMutex);
                    game.serverUi.titleText.SetAction(text.text, TitleTextState::Clock::now());
                } else
                    game.PushRichChat(std::move(text));
            }
            return in.ok;
        }
        case 0x03: {
            game.motionState.serverTick = in.U64();
            auto ticks = static_cast<int64_t>(in.U64());
            if (in.ok) {
                game.NoteTime(ticks == INT64_MIN ? 0 : std::abs(ticks));
                game.SetDayCycle(ticks >= 0);
            }
            return in.ok;
        }
        case 0x05: {
            int x, y, z;
            in.Position(x, y, z);
            if (in.ok) {
                world.spawn[0] = x;
                world.spawn[1] = y;
                world.spawn[2] = z;
                world.haveWorldSpawn = true;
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
                std::lock_guard lock(game.statusMutex);
                game.playerState.vitals.health = health;
                game.playerState.vitals.hunger = float(hunger);
                game.playerState.vitals.saturation = saturation;
                game.playerState.vitals.known = true;
            }
            if (health <= 0) {
                std::lock_guard lock(game.playerState.deathMutex);
                game.playerState.deathCause = "";
                game.playerState.deathPending = true;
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
            return RespawnWorld(mode, dim, difficulty, type == "flat", play.wireDimension != dim);
        }
        case 0x08: { // NetHandlerPlayClient.handlePlayerPosLook (relative to the current client pose).
            java::PositionLook previous{play.position, game.motionState.pose.yaw, game.motionState.pose.pitch,
                                        0};
            java::session::Correction correction;
            if (!play.joined || !protocol->ReadCorrection(in, previous, correction))
                return false;
            const auto& next = correction.pose;
            const auto [x, y, z] = next.position;
            // Protocol 763 applies rotation directly, including accumulated full turns.
            const float yaw = play.modern ? next.yaw : std::fmod(next.yaw, 360.0f);
            const float pitch = play.modern ? next.pitch : std::fmod(next.pitch, 360.0f);
            const bool initial = !game.motionState.pose.known;
            play.position = next.position;
            game.motionState.pose = {
                float(x), float(y), float(z), yaw, pitch, yaw, game.motionState.pose.onGround, true};
            if (initial) {
                loading.startPos[0] = float(x);
                loading.startPos[1] = float(y);
                loading.startPos[2] = float(z);
                loading.haveStartPos = true;
            }
            perlin::session::ServerMotion motion;
            motion.poseChanged = true;
            motion.teleport = true;
            motion.hasRotation = true;
            motion.pos[0] = x;
            motion.pos[1] = y;
            motion.pos[2] = z;
            motion.yaw = yaw;
            motion.pitch = pitch;
            motion.javaRelativeAxes = next.relative & 7;
            game.QueueServerMotion(motion);
            // The reply is sent immediately and does not update the reported position used by
            // onUpdateWalkingPlayer, so the next tick still compares against the old values.
            correction.pose.yaw = yaw;
            correction.pose.pitch = pitch;
            if (!protocol->SendCorrection(correction))
                return false;
            loading.gotSpawn = true;
            loading.initializedSent = true;
            game.state = GameSession::State::InGame;
            if (initial)
                Log("java", "initial position acknowledged in dimension {} ({} columns received)",
                    play.wireDimension, loading.chunksReceived.load());
            return true;
        }
        case 0x09: {
            const int slot = static_cast<int8_t>(in.U8());
            if (!in.ok)
                return false;
            if (slot >= 0 && slot < 9) {
                std::lock_guard lock(game.statusMutex);
                game.inventory.selected = slot;
            }
            return true;
        }
        case 0x04: {
            auto eid = in.Var();
            int slot = game.IsJava1122() ? static_cast<int>(in.Var()) : static_cast<int16_t>(in.U16());
            java::Slot item;
            if (!java::ReadSlot(in, item))
                return false;
            auto name = game.IsJava1122() ? java::v1122::ItemName(item.id, item.damage)
                                          : java::ItemName(item.id, item.damage);
            if (slot == 0)
                entities.SetHeld(eid, name, item.damage);
            else if (game.IsJava1122() && slot == 1) {
                entities.SetOffHand(eid, name, item.damage);
            } else if (slot >= (game.IsJava1122() ? 2 : 1) && slot <= (game.IsJava1122() ? 5 : 4)) {
                auto details = java::DescribeSlot(item);
                entities.SetArmor(eid, (game.IsJava1122() ? 5 : 4) - slot, name, details.color,
                                  !details.enchants.empty());
            }
            return true;
        }
        default:
            return false;
        }
    }

    bool java::PlayPackets::JoinWorld(uint32_t eid, uint8_t mode, int dim, int difficulty, bool flat) {
        auto& play = game.javaPlay;
        auto& world = game.worldState;

        // GameType.getByID(mode & ~8): unknown ids are Survival.
        const int baseMode = mode & ~8;
        const int joinType = baseMode == 3 ? 6 : (baseMode >= 0 && baseMode <= 2 ? baseMode : 0);
        game.motionState.runtimeId = eid;
        game.motionState.uniqueId = eid;
        world.hardcore = (mode & 8) != 0;
        game.playerState.isFlying = false;
        game.javaPlayer.ApplyGameType(joinType);
        play.skyLight = dim == 0;
        play.wireDimension = dim;
        world.dimensionId = Dimension(dim);
        world.flatWorld = flat;
        game.motionState.DismountJava();
        play.passengers.clear();
        play.eyeHeight = 1.62f;
        play.cameraEntity = 0;
        {
            std::lock_guard lock(world.settingsMutex);
            world.settings.known = true;
            world.settings.difficulty = difficulty;
            world.settings.worldGameMode = game.playerState.gameType;
        }
        game.playerName = play.Transport()->Username();
        game.connectionState.playerUuid = java::CanonicalUuid(play.Transport()->UUID());
        game.entities.SetSelf(game.motionState.runtimeId, game.connectionState.playerUuid);
        {
            std::lock_guard lock(game.serverUi.tabMutex);
            auto textures = play.ownTextures.value_or(java::Textures{});
            if (!play.ownTextures)
                textures.slim = java::DefaultSlim(game.connectionState.playerUuid);
            game.javaWorld.QueueSkin(game.connectionState.playerUuid, textures);
        }
        world.serial = NextJavaWorld();
        play.joined = true;
        game.javaPlayer.SendClientSettings();
        java::Writer brand;
        brand.String(play.modern ? "minecraft:brand" : "MC|Brand");
        brand.String("vanilla");
        Send(0x17, brand);

        if (play.modern) {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
            java::Writer session;
            if (play.chatSigner.Announce(game.connectionState.playerUuid, millis, session))
                return play.Transport()->Send(0x06, session.bytes);
        }

        return true;
    }

    bool java::PlayPackets::RespawnWorld(uint8_t mode, int dim, int difficulty, bool flat,
                                         bool dimensionChanged) {
        auto& play = game.javaPlay;
        auto& world = game.worldState;

        Log("java", "respawn dimension {} -> {} (reload={})", play.wireDimension, dim, dimensionChanged);
        game.loadProgress.initializedSent = false;
        game.loadProgress.gotSpawn = false;
        game.loadProgress.haveStartPos = false;
        {
            std::lock_guard lock(game.blockChanges.crackMutex);
            game.blockChanges.crackStates.clear();
        }
        game.DropFormsForWorldChange();
        play.ResetPlayExtras(false);
        // Compare the wire IDs, not the three render dimensions: proxy IDs can map to the same render dimension.
        // A normal same-dimension death keeps the existing WorldClient, just as vanilla does.
        if (dimensionChanged) {
            game.netLevel.Clear();
            game.blockEntities.Clear();
            game.entities.Clear();
            game.entities.SetSelf(game.motionState.runtimeId, game.connectionState.playerUuid);
            world.haveWorldSpawn = false;
            for (const auto& [uuid, texture] : play.skinRequests) {
                if (auto cached = play.skinCache.find(SkinCacheKey(texture)); cached != play.skinCache.end())
                    game.entities.SetSkin(uuid, cached->second);
            }
        }
        game.motionState.serverMotions.clear();
        // Minecraft.setDimensionAndSpawnPlayer creates a new EntityPlayerSP: empty inventory,
        // hotbar slot 0, a new player container, default attributes and no vehicle. The
        // controller (and the hotbar slot it last reported) is kept.
        {
            std::lock_guard lock(game.statusMutex);
            const bool wasOpen = game.inventoryWindow.open || play.inventory.window;
            game.javaInventory.ResetWindowLocked();
            play.inventory.ResetPlayer();
            play.creativeSnapshot = {};
            game.inventory.selected = 0;
            play.slotViewCache = {};
            game.javaInventory.SyncInventoryLocked();
            play.serverClosed = wasOpen;
            game.playerState.activeEffects.clear();
            play.cooldowns1122.clear();
            game.playerState.vitals.maxHealth = 20;
        }
        {
            std::lock_guard lock(game.playerState.attrMutex);
            game.playerState.ownAttributes["minecraft:movement"] = 0.1f;
            game.javaPlayer.ResetAttributesLocked();
        }
        play.sprintState = -1;
        game.motionState.DismountJava();
        play.passengers.clear();
        play.eyeHeight = 1.62f;
        play.cameraEntity = 0;
        game.javaWorld.SetSleeping(game.motionState.runtimeId, false);
        game.motionState.pose = {};
        game.javaSession->ResetMovement();
        play.position = {};
        play.sentSprint = play.sentSneak = false;
        play.skyLight = dim == 0;
        play.wireDimension = dim;
        world.dimensionId = Dimension(dim);
        world.flatWorld = flat;
        game.playerState.isFlying = false;
        game.javaPlayer.ApplyGameType(mode == 3 ? 6 : (mode <= 2 ? static_cast<int>(mode) : 0));
        world.serial = NextJavaWorld();
        {
            std::lock_guard lock(world.settingsMutex);
            world.settings.difficulty = difficulty;
            world.settings.worldGameMode = game.playerState.gameType;
        }
        {
            std::lock_guard lock(game.playerState.deathMutex);
            game.playerState.deathPending = false;
        }
        return true;
    }
}
