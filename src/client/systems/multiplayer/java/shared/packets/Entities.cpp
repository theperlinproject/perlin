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

    bool java::PlayPackets::DecodeEntities(uint32_t id, java::Reader& in) {
        auto& motion = game.motionState;
        auto& world = game.javaWorld;
        auto& play = game.javaPlay;
        auto& entities = game.entities;
        auto& uiState = game.serverUi;

        switch (id) {
        case 0x0a: {
            auto eid = in.Var();
            int x, y, z;
            in.Position(x, y, z);
            if (!in.ok || in.Remaining())
                return false;
            world.SetSleeping(eid, true);
            const double bx = x + .5, by = y + .6875, bz = z + .5;
            if (eid == motion.runtimeId) {
                perlin::session::ServerMotion m;
                m.poseChanged = true;
                m.teleport = true;
                m.pos[0] = bx;
                m.pos[1] = by;
                m.pos[2] = bz;
                game.QueueServerMotion(m);
                play.position = {bx, by, bz};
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
                if (eid == motion.runtimeId)
                    game.NoteHurt();
                else
                    entities.Hurt(eid);
            } else if (action == 2) {
                world.SetSleeping(eid, false);
            } else if (play.modern && (action == 4 || action == 5)) {
                perlin::session::ParticleEvent event;
                event.javaCriticalTarget = eid;
                event.data = action;
                game.PushParticle(std::move(event));
            }
            return true;
        }
        case 0x0c: {
            auto eid = in.Var();
            auto uuid = java_session_detail::HexUuid(in.Raw(16));
            auto pos = EntityPosition(in, game.IsJava1122() || play.modern);
            float yaw = Angle(in.U8()), pitch = Angle(in.U8());
            auto item = (game.IsJava1122() || play.modern) ? -1 : static_cast<int16_t>(in.U16());
            std::vector<java::Metadata> meta;
            if (!play.modern && !ReadEntityMetadata(in, eid, "minecraft:player", true, true, meta))
                return false;
            std::string name;
            int mode = -1;
            {
                std::lock_guard lock(uiState.tabMutex);
                for (auto& p : uiState.tabPlayers)
                    if (p.uuid == uuid) {
                        name = p.name;
                        p.uid = eid;
                        mode = p.javaGameMode;
                        break;
                    }
                if (!play.skinRequests.contains(uuid)) {
                    java::Textures textures;
                    textures.slim = java::DefaultSlim(uuid);
                    world.QueueSkin(uuid, textures);
                }
            }
            entities.AddPlayer(eid, eid, uuid, name, pos, pitch, yaw, yaw, 0, java::ItemName(item, 0), true);
            entities.SetJavaPlayerInfo(uuid, name, mode);
            entities.SetBoundingBox(eid, .6f, 1.8f);
            world.ApplyMetadata(eid, meta);
            return true;
        }
        case 0x0d: {
            auto item = in.Var(), collector = in.Var();
            if (game.IsJava1122())
                in.Var(); // number of items collected
            if (in.ok)
                entities.Pickup(item, collector);
            return in.ok;
        }
        case 0x0e: {
            auto eid = in.Var();
            if (game.IsJava1122())
                in.Raw(16); // object UUID
            auto kind = in.U8();
            auto pos = EntityPosition(in, game.IsJava1122());
            float pitch = Angle(in.U8()), yaw = Angle(in.U8());
            int32_t data = static_cast<int32_t>(in.U32());
            glm::dvec3 velocity{0};
            if (game.IsJava1122() || data > 0)
                velocity = EntityVelocity(in);
            if (!in.ok)
                return false;
            auto type = ObjectType(kind, game.IsJava1122());
            if (!type.empty()) {
                int variant = kind == 10 ? data : 0;
                if (kind == 70) {
                    const uint32_t packed = static_cast<uint32_t>(data);
                    const auto raw = static_cast<uint16_t>(((packed & 0xfff) << 4) | ((packed >> 12) & 15));
                    variant = game.blockPalette.RuntimeId(world.ResolveBlock(raw));
                }
                entities.AddEntity(eid, eid, type, pos, pitch, yaw, yaw, 0, 1, variant, 0, 0, true);
                if (kind == 1)
                    entities.SetBoundingBox(eid, game.IsJava1122() ? 1.375f : 1.5f,
                                            game.IsJava1122() ? .5625f : .6f);
                else if (kind == 10)
                    entities.SetBoundingBox(eid, .98f, .7f);
                else if (kind == 71) {
                    entities.SetBoundingBox(eid, .75f, .75f);
                    entities.SetProperty(eid, "item_frame_direction", static_cast<float>(data));
                } else if (kind == 78)
                    entities.SetBoundingBox(eid, .5f, 1.975f);
                if ((game.IsJava1122() || data > 0) && kind != 71)
                    entities.SetMotion(eid, velocity);
            }
            return true;
        }
        case 0x0f: {
            auto eid = in.Var();
            if (game.IsJava1122())
                in.Raw(16);
            auto type = MobType(game.IsJava1122() ? static_cast<int>(in.Var()) : in.U8(), game.IsJava1122());
            auto pos = EntityPosition(in, game.IsJava1122());
            float yaw = Angle(in.U8()), pitch = Angle(in.U8()), head = Angle(in.U8());
            auto velocity = EntityVelocity(in);
            std::vector<java::Metadata> meta;
            if (!ReadEntityMetadata(in, eid, type, false, true, meta))
                return false;
            if (!type.empty()) {
                entities.AddEntity(eid, eid, type, pos, pitch, yaw, head, 0, 1, 0, 0, 0, true);
                entities.SetMotion(eid, velocity);
                world.ApplyMetadata(eid, meta);
            }
            return true;
        }
        case 0x10: {
            auto eid = in.Var();
            if (game.IsJava1122())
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
            auto pos = EntityPosition(in, game.IsJava1122());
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
            if (eid == motion.runtimeId) {
                perlin::session::ServerMotion m;
                m.hasVelocity = true;
                m.javaVelocity = {x, y, z};
                game.QueueServerMotion(m);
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
                if (static_cast<int64_t>(eid) == motion.ridingUid.load()) {
                    motion.DismountJava();
                }

                if (const auto vehicle = play.passengers.find(eid); vehicle != play.passengers.end()) {
                    for (const auto rider : vehicle->second) {
                        entity::Entity passenger;
                        if (entities.Find(rider, passenger) && passenger.vehicleUid == eid)
                            entities.SetVehicle(rider, 0);
                    }

                    play.passengers.erase(vehicle);
                }

                if (game.IsJava1122() || play.modern) {
                    std::lock_guard lock(game.worldExtraMutex);
                    play.attachedRockets.erase(eid);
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
                    return (game.IsJava1122() || play.modern) ? java::v1122::RelativeCoordinate(in)
                                                              : static_cast<int8_t>(in.U8()) / 32.0;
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
            const auto pos = EntityPosition(in, game.IsJava1122());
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
                const bool self = eid == motion.runtimeId;
                entity::Entity e;
                const bool known = !self && entities.Find(eid, e);
                // EntityLivingBase.handleStatusUpdate plays the player's sound at
                // the damaged entity, not at the attacker. An attack or arm swing
                // alone does not prove a hit and must never synthesize hurt audio.
                if (self || (known && e.isPlayer)) {
                    static thread_local std::mt19937 rng{std::random_device{}()};
                    std::uniform_real_distribution<float> random(0.f, 1.f);
                    perlin::session::SoundRequest sound;
                    sound.name = java::PlayerStatusSound(action);
                    sound.x = float(self ? play.position[0] : e.pos.x);
                    sound.y = float(self ? play.position[1] : e.pos.y);
                    sound.z = float(self ? play.position[2] : e.pos.z);
                    const float a = random(rng), b = random(rng);
                    sound.pitch = java::LivingDamagePitch(a, b);
                    sound.serverInitiated = true;
                    game.PushSound(std::move(sound));
                }
                if (action == 2) {
                    if (self)
                        game.NoteHurt();
                    else
                        entities.Hurt(eid);
                } else
                    entities.Die(eid);
            } else if (action == 9 && eid == motion.runtimeId)
                game.playerState.serverStoppedUsingItem = true;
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
            if (static_cast<uint64_t>(static_cast<uint32_t>(eid)) == motion.runtimeId) {
                const int64_t old = motion.ridingUid.load();
                if (known) {
                    motion.ridingUid = vehicle;
                    if (!old) {
                        std::lock_guard lock(game.statusMutex);
                        uiState.titleText.SetAction("Press LSHIFT to dismount", TitleTextState::Clock::now());
                    }
                } else if (old) {
                    // Dismounting places the rider on top of the old vehicle.
                    motion.ridingUid = 0;
                    entity::Entity previous;
                    if (entities.FindUnique(old, previous)) {
                        perlin::session::ServerMotion m;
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
                        m.yaw = motion.pose.yaw;
                        m.pitch = motion.pose.pitch;
                        game.QueueServerMotion(m);
                        play.position = {m.pos[0], m.pos[1], m.pos[2]};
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
            const bool player = eid == motion.runtimeId || (known && e.isPlayer);
            if (!ReadEntityMetadata(in, eid, known ? std::string_view(e.type) : std::string_view{}, player,
                                    player || (known && !e.isItem), meta))
                return false;
            world.ApplyMetadata(eid, meta);
            return true;
        }
        case 0x1d: {
            auto eid = in.Var();
            auto effect = in.U8();
            const int amp = static_cast<int8_t>(in.U8());
            const auto duration = static_cast<int32_t>(in.Var());
            const auto effectFlags = in.U8();
            bool particles = game.IsJava1122() ? (effectFlags & 2) != 0 : effectFlags != 0;
            if (!in.ok)
                return false;
            if (eid == motion.runtimeId) {
                std::lock_guard lock(game.statusMutex);
                std::erase_if(game.playerState.activeEffects, [&](const auto& e) {
                    return e.id == effect;
                });
                game.playerState.activeEffects.push_back(
                    {effect, amp, duration, static_cast<uint64_t>(motion.authTick), false, particles});
            }
            return true;
        }
        case 0x1e: {
            auto eid = in.Var();
            auto effect = in.U8();
            if (in.ok && eid == motion.runtimeId) {
                std::lock_guard lock(game.statusMutex);
                std::erase_if(game.playerState.activeEffects, [&](const auto& e) {
                    return e.id == effect;
                });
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
            std::lock_guard lock(game.statusMutex);
            game.playerState.vitals.level = level;
            game.playerState.vitals.xpProgress = progress;
            return true;
        }
        case 0x20: {
            auto eid = in.Var();
            auto count = play.modern ? in.Var() : in.U32();
            if (!in.ok || count > in.Remaining() / 10)
                return false;
            for (uint32_t i = 0; i < count; i++) {
                auto name = in.String(play.modern ? 32767 * 4 : 64 * 4);
                if (play.modern) {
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
                    if (eid == motion.runtimeId && name == "generic.movementSpeed" &&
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
                if (eid == motion.runtimeId && name == "generic.movementSpeed") {
                    std::lock_guard lock(game.playerState.attrMutex);
                    if (std::isfinite(sprintMult)) {
                        play.movementAttribute = {value, sprintMult};
                        game.playerState.ownAttributes["minecraft:movement"] =
                            static_cast<float>(std::clamp(value, 0.0, 1024.0));
                    }
                } else if (play.modern && eid != motion.runtimeId &&
                           name == "minecraft:generic.knockback_resistance") {
                    entities.SetJavaKnockbackResistance(eid, value);
                } else if (play.modern && eid == motion.runtimeId &&
                           name == "minecraft:generic.attack_speed") {
                    std::lock_guard lock(game.playerState.attrMutex);
                    play.attack1201.speed = std::clamp(value, 0.0, 1024.0);
                } else if (game.IsJava1122() && eid == motion.runtimeId && name == "generic.attackSpeed") {
                    std::lock_guard lock(game.playerState.attrMutex);
                    play.attackCooldown.speed = std::clamp(value, 0.0, 1024.0);
                } else if (eid == motion.runtimeId && name == "generic.maxHealth") {
                    std::lock_guard lock(game.statusMutex);
                    game.playerState.vitals.maxHealth = static_cast<float>(std::clamp(value, 1.0, 1024.0));
                } else if (name == "generic.maxHealth")
                    entities.SetAttribute(eid, "minecraft:health", 0,
                                          static_cast<float>(std::clamp(value, 1.0, 1024.0)),
                                          static_cast<float>(std::clamp(value, 1.0, 1024.0)));
            }
            return in.ok;
        }
        default:
            return false;
        }
    }
}
