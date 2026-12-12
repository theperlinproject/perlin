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

    bool java::PlayPackets::DecodeWorld(uint32_t id, java::Reader& in) {
        auto& changes = game.blockChanges;
        auto& world = game.worldState;
        auto& play = game.javaPlay;

        switch (id) {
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
                game.netLevel.RemoveChunk(x, z);
                game.blockEntities.RemoveChunk(x, z);
                game.javaWorld.RefreshColumnBorder(x, z);
                return true;
            } // doPreChunk(x, z, false)
            // Chunk.fillChunk reads only the bytes it needs; a short array fails in the
            // scheduled task without closing the connection.
            const auto expected = java::ColumnBytes(mask, play.skyLight, full);
            if (data.size() < expected) {
                Log("java", "ignored short chunk {},{} ({} of {} bytes)", x, z, data.size(), expected);
                return true;
            }
            java::Reader col{data.first(expected)};
            game.javaWorld.ReadColumn(col, x, z, mask, play.skyLight, full);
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
                    game.javaWorld.SetBlock(cx * 16 + (pos >> 12), (pos & 255), cz * 16 + ((pos >> 8) & 15),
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
                game.javaWorld.SetBlock(x, y, z, static_cast<uint16_t>(b));
            return true;
        }
        case 0x24: {
            java::BlockAction action;
            if (!java::ReadBlockAction(in, action))
                return false;
            if (!play.modern && (action.y < 0 || action.y > 255))
                return true;
            if (action.ChestLid())
                game.blockEntities.SetLidOpen(action.x, action.y, action.z, action.value > 0);
            if (action.block == 25 && action.value < 25) {
                static constexpr const char* instruments[] = {"note.harp", "note.bd", "note.snare",
                                                              "note.hat", "note.bass"};
                perlin::session::SoundRequest r;
                r.name = instruments[std::min<size_t>(action.action, 4)];
                r.x = action.x + .5f;
                r.y = action.y + .5f;
                r.z = action.z + .5f;
                r.volume = 3;
                r.pitch = std::pow(2.f, (int(action.value) - 12) / 12.f);
                r.serverInitiated = true;
                game.PushSound(std::move(r));
                java::ParticleBurst burst;
                burst.id = 23;
                burst.position = {action.x + .5f, action.y + 1.2f, action.z + .5f};
                burst.offset[0] = action.value / 24.f;
                burst.speed = 1;
                perlin::session::ParticleEvent event;
                event.javaBurst = burst;
                game.PushParticle(std::move(event));
            }
            return true;
        }
        case 0x25: {
            java::BlockBreakAnimation animation;
            if (!java::ReadBreakAnimation(in, animation))
                return false;
            if (animation.entity == game.motionState.runtimeId)
                return true;
            std::lock_guard lock(changes.crackMutex);
            std::erase_if(changes.crackStates, [&](const perlin::session::BlockChanges::CrackState& c) {
                return c.javaBreaker == animation.entity;
            });
            const int bottom = play.modern ? play.dimension.bottom * 16 : 0;
            const int top = play.modern ? bottom + play.dimension.sections * 16 : 256;
            if (!animation.Clear() && animation.y >= bottom && animation.y < top &&
                changes.crackStates.size() < 1024) {
                perlin::session::BlockChanges::CrackState c{};
                c.x = animation.x;
                c.y = animation.y;
                c.z = animation.z;
                c.javaBreaker = animation.entity;
                c.javaStage = animation.stage;
                c.since = std::chrono::steady_clock::now();
                changes.crackStates.push_back(c);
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
                if (!game.javaWorld.ReadColumn(in, c.x, c.z, c.mask, sky, true))
                    return false;
            return in.ok && in.Remaining() == 0;
        }
        case 0x27: { // S27: Explosion.doExplosionB(true) clears the listed cells, then the motion is added.
            const double x = play.modern ? in.F64() : in.F32();
            const double y = play.modern ? in.F64() : in.F32();
            const double z = play.modern ? in.F64() : in.F32();
            const float radius = in.F32();
            const auto n = play.modern ? in.Var() : in.U32();
            if (!in.ok || in.Remaining() < 12 || n > (in.Remaining() - 12) / 3)
                return false;
            const bool finite = std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
                                std::abs(x) < 3.0e7f && std::abs(y) < 3.0e7f && std::abs(z) < 3.0e7f;
            const int bx = finite ? static_cast<int>(play.modern ? std::floor(x) : x) : 0;
            const int by = finite ? static_cast<int>(play.modern ? std::floor(y) : y) : 0;
            const int bz = finite ? static_cast<int>(play.modern ? std::floor(z) : z) : 0;

            for (uint32_t i = 0; i < n; i++) {
                int dx = static_cast<int8_t>(in.U8()), dy = static_cast<int8_t>(in.U8()),
                    dz = static_cast<int8_t>(in.U8());
                if (finite)
                    game.javaWorld.SetBlock(bx + dx, by + dy, bz + dz, 0);
            }
            perlin::session::ServerMotion motion;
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
                game.QueueServerMotion(motion);
            if (finite) {
                perlin::session::SoundRequest boom;
                boom.name = "random.explode";
                boom.x = x;
                boom.y = y;
                boom.z = z;
                boom.volume = 4;
                boom.pitch = .7f;
                boom.serverInitiated = true;
                game.PushSound(std::move(boom));
                java::ParticleBurst burst;
                burst.id = (radius >= 2 && std::isfinite(radius)) ? 2 : 1;
                burst.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                burst.count = 1;
                perlin::session::ParticleEvent event;
                event.javaBurst = burst;
                game.PushParticle(std::move(event));
            }
            return true;
        }
        case 0x28: {
            java::WorldEffect effect;
            if (!java::ReadWorldEffect(in, effect))
                return false;
            auto sound = [&](const char* name, float volume = 1, float pitch = 1) {
                perlin::session::SoundRequest r;
                r.name = name;
                r.x = effect.x + .5f;
                r.y = effect.y + .5f;
                r.z = effect.z + .5f;
                r.volume = volume;
                r.pitch = pitch;
                r.global = effect.global;
                r.serverInitiated = true;
                r.bypassListenerRangeCheck = effect.global;
                game.PushSound(std::move(r));
            };
            auto particle = [&](uint32_t id, uint32_t count, float spread) {
                perlin::session::ParticleEvent e;
                java::ParticleBurst p;
                p.id = id;
                p.position = {effect.x + .5f, effect.y + .5f, effect.z + .5f};
                p.offset = {spread, spread, spread};
                p.count = count;
                p.speed = .1f;
                e.javaBurst = p;
                game.PushParticle(std::move(e));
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
                auto runtime = game.blockPalette.RuntimeId(game.javaWorld.ResolveBlock(effect.BreakState()));
                perlin::session::ParticleEvent e;
                e.event = 2001;
                e.x = effect.x;
                e.y = effect.y;
                e.z = effect.z;
                e.data = runtime;
                game.PushParticle(std::move(e));
                perlin::session::SoundRequest r;
                r.kind = perlin::session::SoundRequest::Kind::Level;
                r.name = "break";
                r.x = effect.x + .5f;
                r.y = effect.y + .5f;
                r.z = effect.z + .5f;
                r.extra = runtime;
                game.PushSound(std::move(r));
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
            if (!java::ReadNamedSound(in, sound, game.IsJava1122()))
                return false;
            if (!std::isfinite(sound.volume) || sound.volume <= 0)
                return true;
            perlin::session::SoundRequest r;
            r.name = std::move(sound.name);
            r.x = float(sound.x);
            r.y = float(sound.y);
            r.z = float(sound.z);
            r.volume = sound.volume;
            r.pitch = sound.pitch;
            r.serverInitiated = true;
            game.PushSound(std::move(r));
            return true;
        }
        case 0x2a: {
            java::ParticleBurst burst;
            if (!java::ReadParticleBurst(in, burst, game.IsJava1122()))
                return false;
            if (!burst.Finite() || !burst.SpawnCount())
                return true;
            perlin::session::ParticleEvent event;
            if (burst.IsBlock())
                event.data = game.javaWorld.ResolveBlock(burst.BlockState());
            event.javaBurst = burst;
            game.PushParticle(std::move(event));
            return true;
        }
        case 0x2b: {
            auto reason = in.U8();
            float value = in.F32();
            if (!in.ok)
                return false;
            // NetHandlerPlayClient.handleChangeGameState.
            if (reason == 0)
                game.PushRichChat(java::ReadRichChat(R"({"translate":"tile.bed.notValid"})"));
            else if (reason == 1)
                world.rainTarget = 1;
            else if (reason == 2)
                world.rainTarget = 0; // 1: WorldInfo.setRaining(true), 2: false
            else if (reason == 3) {
                const int m = std::isfinite(value) ? static_cast<int>(std::floor(value + 0.5f)) : 0;
                game.javaPlayer.ApplyGameType(m == 3 ? 6 : (m >= 0 && m <= 2 ? m : 0));
            } // MathHelper.floor_float(f + 0.5F)
            else if (reason == 4)
                world.creditsRequested = true; // GuiWinGame; C16 PERFORM_RESPAWN when it closes.
            else if (reason == 6) {
                perlin::session::SoundRequest r;
                r.name = "random.successful_hit";
                r.x = float(play.position[0]);
                r.y = float(play.position[1] + 1.62);
                r.z = float(play.position[2]);
                r.volume = .18f;
                r.pitch = .45f;
                r.serverInitiated = true;
                game.PushSound(std::move(r));
            } else if (reason == 7 && std::isfinite(value))
                world.rainTarget = std::clamp(value, 0.f, 1.f);
            else if (reason == 8 && std::isfinite(value))
                world.thunderTarget = std::clamp(value, 0.f, 1.f);
            else if (reason == 10) {
                perlin::session::SoundRequest r;
                r.name = "mob.guardian.curse";
                r.x = float(play.position[0]);
                r.y = float(play.position[1]);
                r.z = float(play.position[2]);
                r.volume = 1;
                r.pitch = 1;
                r.serverInitiated = true;
                game.PushSound(std::move(r));
            }
            return true;
        }
        case 0x2c: {
            auto eid = in.Var();
            auto kind = in.U8();
            auto pos = EntityPosition(in, game.IsJava1122());
            if (!in.ok || in.Remaining())
                return false;
            if (kind == 1) {
                if (play.lightning.size() >= 128) {
                    game.entities.RemoveRuntime(play.lightning.begin()->first);
                    play.lightning.erase(play.lightning.begin());
                }
                game.entities.AddEntity(eid, eid, "minecraft:lightning_bolt", pos, 0, 0, 0, 0, 1, 0, 0, 0,
                                        true);
                play.lightning[eid] = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
                perlin::session::SoundRequest thunder;
                thunder.name = "ambient.weather.thunder";
                thunder.x = float(pos.x);
                thunder.y = float(pos.y);
                thunder.z = float(pos.z);
                thunder.volume = 8;
                thunder.serverInitiated = true;
                game.PushSound(thunder);
                thunder.name = "random.explode";
                thunder.volume = 2;
                game.PushSound(thunder);
            }
            return true;
        }
        default:
            return false;
        }
    }
}
