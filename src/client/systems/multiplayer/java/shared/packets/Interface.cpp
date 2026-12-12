#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/1.20.1/Java1201Traits.hpp"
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

    bool java::PlayPackets::DecodeInterface(uint32_t id, java::Reader& in) {
        auto& motion = game.motionState;
        auto& uiState = game.serverUi;
        auto& entities = game.entities;
        auto& play = game.javaPlay;

        switch (id) {
        case 0x2d:
        case 0x2e:
        case 0x2f:
        case 0x30:
        case 0x31:
        case 0x32:
            return game.javaInventory.HandleWindowPacket(id, in);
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
            game.blockEntities.Set(sign.x, sign.y, sign.z, nbt);
            return true;
        }
        case 0x34: {
            java::MapPatch patch;
            bool iconsChanged = true;
            const bool decoded = play.modern ? java::v763::ReadMap(in, patch, iconsChanged)
                                             : java::ReadMapPatch(in, patch, game.IsJava1122());
            if (!decoded) {
                if (!in.ok)
                    return false;
                in.Raw(in.Remaining());
                return in.ok;
            }
            std::lock_guard lock(game.worldExtraMutex);
            if (uiState.maps.size() >= 256 && !uiState.maps.contains(patch.id))
                uiState.maps.erase(uiState.maps.begin());
            auto& m = uiState.maps[patch.id];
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
                        m.pixels[y * 128 + x] =
                            play.modern ? java::v763::MapPixel(code) : java::MapArgb(code, x, y);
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
                game.blockEntities.Remove(x, y, z);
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
                if (auto raw = game.netLevel.GetJavaBlock(x, y, z);
                    raw && (*raw >> 4) == 144 && type >= 0 && type < 5) {
                    auto& palette = game.blockPalette;
                    const int face = std::clamp(int(*raw & 7), 1, 5);
                    if (auto hash = palette.FindHashMatching(names[type],
                                                             {{"facing_direction", std::to_string(face)}}))
                        game.netLevel.SetJavaAppearance(x, y, z, palette.Intern(hash));
                }
            }
            game.blockEntities.Set(x, y, z, nbt);
            return true;
        }
        case 0x36: {
            int x, y, z;
            in.Position(x, y, z);
            if (!in.ok || in.Remaining())
                return false;
            if (y >= 0 && y < 256)
                game.QueueSignEditor(x, y, z, true);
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
            std::lock_guard lock(uiState.tabMutex);
            for (uint32_t i = 0; i < count; i++) {
                auto uuid = java_session_detail::HexUuid(in.Raw(16));
                auto found =
                    std::find_if(uiState.tabPlayers.begin(), uiState.tabPlayers.end(), [&](const auto& p) {
                        return p.uuid == uuid;
                    });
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
                    if (found == uiState.tabPlayers.end()) {
                        perlin::session::TabPlayer p;
                        p.uuid = uuid;
                        p.name = name;
                        p.javaGameMode = mode;
                        p.javaLatency = latency;
                        p.javaDisplayName = display;
                        uiState.tabPlayers.push_back(std::move(p));
                    } else {
                        found->name = name;
                        found->javaGameMode = mode;
                        found->javaLatency = latency;
                        found->javaDisplayName = display;
                    }
                    entities.SetJavaPlayerInfo(uuid, name, mode);
                    if (uuid == game.connectionState.playerUuid && textures.Empty() && play.ownTextures)
                        textures = *play.ownTextures;
                    game.javaWorld.QueueSkin(uuid, textures);
                } else if (action == 1) {
                    int mode = static_cast<int>(in.Var());
                    if (found != uiState.tabPlayers.end()) {
                        found->javaGameMode = mode;
                        entities.SetJavaPlayerInfo(uuid, found->name, mode);
                    }
                } else if (action == 2) {
                    auto latency = static_cast<int32_t>(in.Var());
                    if (found != uiState.tabPlayers.end())
                        found->javaLatency = latency;
                } else if (action == 3) {
                    std::optional<std::string> display;
                    if (in.U8())
                        display = Chat(in.String());
                    if (found != uiState.tabPlayers.end())
                        found->javaDisplayName = std::move(display);
                } else if (found != uiState.tabPlayers.end())
                    uiState.tabPlayers.erase(found);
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
            play.invulnerable = (f & 1) != 0;
            game.playerState.isFlying = (f & 2) != 0;
            game.playerState.mayFly = (f & 4) != 0;
            game.playerState.instabuild = (f & 8) != 0;
            if (std::isfinite(fly))
                game.playerState.flySpeed = fly;
            if (std::isfinite(walk))
                game.playerState.walkSpeed = walk;
            ++game.playerState.abilitiesSeq;
            return true;
        }
        case 0x3a: {
            std::vector<std::string> values;
            if (!java::ReadStringList(in, values))
                return false;
            std::lock_guard lock(game.worldExtraMutex);
            if (play.completionPending) {
                play.completion = std::pair{std::move(*play.completionPending), std::move(values)};
                play.completionPending.reset();
            }
            return true;
        }
        case 0x3b: {
            auto name = in.String(play.modern ? 32767 * 4 : 16 * 4);
            auto mode = in.U8();
            std::string display;
            if (mode == 0 || mode == 2) {
                if (play.modern) {
                    display = java::ChatText(in.String());
                    in.Var();
                } else {
                    display = in.String(32 * 4);
                    in.String(16 * 4);
                }
            }
            if (!in.ok)
                return false;
            std::lock_guard lock(uiState.mutex);
            const bool exists = uiState.objectives.contains(name);
            if (mode == 1 && exists) {
                uiState.objectives.erase(name);
                std::erase_if(uiState.scoreValues, [&](const auto& p) {
                    return p.first.objective == name;
                });
                if (uiState.sidebarObjective == name)
                    uiState.sidebarObjective.clear();
                for (auto& slot : play.displayObjectives)
                    if (slot == name)
                        slot.clear();
            } else if (mode == 0 && !exists)
                uiState.objectives[name] = {name, display, 1};
            else if (mode == 2 && exists)
                uiState.objectives[name].display = display;
            uiState.scoreboardCache.Invalidate();
            return true;
        }
        case 0x3c: {
            auto name = in.String();
            auto action = in.Var();
            auto objective = in.String(play.modern ? 32767 * 4 : 64);
            int32_t score = 0;
            if (action == 0)
                score = static_cast<int32_t>(in.Var());
            else if (action != 1)
                return false;
            if (!in.ok)
                return false;
            std::lock_guard lock(uiState.mutex);
            auto [it, inserted] =
                play.scoreIds.try_emplace(name, static_cast<int64_t>(play.scoreIds.size() + 1));
            if (action == 0)
                uiState.scoreValues[{objective, it->second}] = {name, score, 0};
            else
                std::erase_if(uiState.scoreValues, [&](const auto& p) {
                    return p.first.id == it->second && (objective.empty() || p.first.objective == objective);
                });
            uiState.scoreboardCache.Invalidate();
            return true;
        }
        case 0x3d: {
            auto slot = in.U8();
            auto name = in.String(play.modern ? 32767 * 4 : 16 * 4);
            if (!in.ok)
                return false;
            if (slot >= play.displayObjectives.size())
                return true;
            std::lock_guard lock(uiState.mutex);
            play.displayObjectives[slot] = uiState.objectives.contains(name) ? name : std::string{};
            uiState.sidebarObjective = play.displayObjectives[1];
            uiState.scoreboardCache.Invalidate();
            return true;
        }
        case 0x3e: {
            java::TeamUpdate update;
            std::string_view reason;
            const auto bytes = in.Remaining();
            if (!java::ConsumeTeamPacket(in, update, reason, game.IsJava1122())) {
                // This packet is independently framed; an invalid cosmetic update must
                // not disconnect the player or corrupt subsequent movement packets.
                const auto now = std::chrono::steady_clock::now();
                if (play.teamWarningAt.time_since_epoch().count() == 0 ||
                    now - play.teamWarningAt >= std::chrono::seconds(5)) {
                    Log("java", "ignored scoreboard team update (0x3e, {} bytes): {}", bytes, reason);
                    play.teamWarningAt = now;
                }
                return in.ok;
            }
            std::lock_guard lock(uiState.mutex);
            play.teams.Apply(update);
            uiState.scoreboardCache.Invalidate();
            return true;
        }
        case 0x3f: {
            auto channel = in.String(80);
            if (!in.ok)
                return false;
            if (channel == "MC|Brand" || channel == "REGISTER" || channel == "UNREGISTER") {
                std::lock_guard lock(game.worldExtraMutex);
                return play.plugins.Read(channel, in);
            }
            if (channel == "MC|TrList" || channel == "MC|BOpen")
                return game.javaScreens.HandleCustomPayload(channel, in);
            auto data = in.Raw(in.Remaining());
            game.scriptMessages.Push(
                channel, std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
            // Unknown extension channels have no vanilla consumer and must not terminate the session.
            return in.ok;
        }
        case 0x43: {
            auto target = in.Var();
            if (!in.ok || in.Remaining())
                return false;
            if (target == motion.runtimeId) {
                play.cameraEntity = 0;
                return true;
            }
            entity::Entity e;
            if (entities.Find(target, e))
                play.cameraEntity = target;
            return true;
        }
        case 0x44: {
            std::lock_guard lock(game.worldExtraMutex);
            return play.border.Read(in, java::WorldBorder::Clock::now());
        }
        case 0x45: {
            auto action = in.Var();
            if (game.IsJava1122() && action == 2) {
                auto message = Chat(in.String());
                if (!java::v1122::Complete(in))
                    return false;
                std::lock_guard lock(game.statusMutex);
                uiState.titleText.SetAction(std::move(message), TitleTextState::Clock::now());
                return true;
            }
            if (game.IsJava1122() && action > 2)
                --action;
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
            std::lock_guard lock(game.statusMutex);
            auto now = TitleTextState::Clock::now();
            if (action == 0)
                uiState.titleText.SetTitle(text, now);
            else if (action == 1)
                uiState.titleText.SetSubtitle(text, now);
            else if (action == 2)
                uiState.titleText.Durations(a, b, c, now);
            else if (action == 3)
                uiState.titleText.Clear(now);
            else
                uiState.titleText.Reset(now);
            return true;
        }
        case 0x47: {
            auto header = Chat(in.String());
            auto footer = Chat(in.String());
            if (!in.ok || in.Remaining())
                return false;
            std::lock_guard lock(uiState.tabMutex);
            uiState.javaTabHeader = std::move(header);
            uiState.javaTabFooter = std::move(footer);
            return true;
        }
        case 0x48: { // NetHandlerPlayClient.handleResourcePack.
            auto url = in.String(32767 * 4);
            auto hash = in.String(40 * 4);
            if (!in.ok)
                return false;
            game.javaScreens.OfferResourcePack(url, hash);
            return true;
        }
        case 0x40: {
            auto reason = Chat(in.String());
            if (!in.ok)
                return false;
            game.SetDisconnectInfo(-1, reason, false);
            game.FailConnect(reason);
            play.Transport()->Close();
            return true;
        }
        case 0x41: {
            auto difficulty = in.U8();
            if (!in.ok)
                return false;
            std::lock_guard lock(game.worldState.settingsMutex);
            game.worldState.settings.difficulty = std::clamp<int>(difficulty, 0, 3);
            return true;
        }
        case 0x42: {
            java::CombatEvent combat;
            if (!combat.Read(in))
                return false;
            if (combat.action == 2 && combat.player == motion.runtimeId) {
                std::lock_guard lock(game.playerState.deathMutex);
                game.playerState.deathCause = Chat(combat.message);
            }
            std::lock_guard lock(game.worldExtraMutex);
            play.combat = std::move(combat);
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
                    if (eid == motion.runtimeId) {
                        std::lock_guard lock(game.statusMutex);
                        game.playerState.vitals.health = float(health->number);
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
