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

    bool GameSession::DecodeJavaEntitiesPacket(uint32_t id, java::Reader& in) {
        switch (id) {
        case 0x0a: {
            auto eid = in.Var();
            int x, y, z;
            in.Position(x, y, z);
            if (!in.ok || in.Remaining())
                return false;
            SetJavaSleeping(eid, true);
            const double bx = x + .5, by = y + .6875, bz = z + .5;
            if (eid == motionState.runtimeId) {
                ServerMotion m;
                m.poseChanged = true;
                m.teleport = true;
                m.pos[0] = bx;
                m.pos[1] = by;
                m.pos[2] = bz;
                QueueServerMotion(m);
                javaPlay.position = {bx, by, bz};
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
                if (eid == motionState.runtimeId)
                    NoteHurt();
                else
                    entities.Hurt(eid);
            } else if (action == 2) {
                SetJavaSleeping(eid, false);
            } else if (javaPlay.modern && (action == 4 || action == 5)) {
                ParticleEvent event;
                event.javaCriticalTarget = eid;
                event.data = action;
                PushParticle(std::move(event));
            }
            return true;
        }
        case 0x0c: {
            auto eid = in.Var();
            auto uuid = java_session_detail::HexUuid(in.Raw(16));
            auto pos = EntityPosition(in, IsJava1122() || javaPlay.modern);
            float yaw = Angle(in.U8()), pitch = Angle(in.U8());
            auto item = (IsJava1122() || javaPlay.modern) ? -1 : static_cast<int16_t>(in.U16());
            std::vector<java::Metadata> meta;
            if (!javaPlay.modern && !ReadJavaEntityMetadata(in, eid, "minecraft:player", true, true, meta))
                return false;
            std::string name;
            int mode = -1;
            {
                std::lock_guard lock(serverUi.tabMutex);
                for (auto& p : serverUi.tabPlayers)
                    if (p.uuid == uuid) {
                        name = p.name;
                        p.uid = eid;
                        mode = p.javaGameMode;
                        break;
                    }
                if (!javaPlay.skinRequests.contains(uuid)) {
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
                    entities.SetBoundingBox(eid, IsJava1122() ? 1.375f : 1.5f, IsJava1122() ? .5625f : .6f);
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
            if (eid == motionState.runtimeId) {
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
                if (static_cast<int64_t>(eid) == motionState.ridingUid.load()) {
                    motionState.DismountJava();
                }

                if (const auto vehicle = javaPlay.passengers.find(eid);
                    vehicle != javaPlay.passengers.end()) {
                    for (const auto rider : vehicle->second) {
                        entity::Entity passenger;
                        if (entities.Find(rider, passenger) && passenger.vehicleUid == eid)
                            entities.SetVehicle(rider, 0);
                    }

                    javaPlay.passengers.erase(vehicle);
                }

                if (IsJava1122() || javaPlay.modern) {
                    std::lock_guard lock(worldExtraMutex);
                    javaPlay.attachedRockets.erase(eid);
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
                    return (IsJava1122() || javaPlay.modern) ? java::v1122::RelativeCoordinate(in)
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
                const bool self = eid == motionState.runtimeId;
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
                    sound.x = float(self ? javaPlay.position[0] : e.pos.x);
                    sound.y = float(self ? javaPlay.position[1] : e.pos.y);
                    sound.z = float(self ? javaPlay.position[2] : e.pos.z);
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
            } else if (action == 9 && eid == motionState.runtimeId)
                playerState.serverStoppedUsingItem = true;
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
            if (static_cast<uint64_t>(static_cast<uint32_t>(eid)) == motionState.runtimeId) {
                const int64_t old = motionState.ridingUid.load();
                if (known) {
                    motionState.ridingUid = vehicle;
                    if (!old) {
                        std::lock_guard lock(statusMutex);
                        serverUi.titleText.SetAction("Press LSHIFT to dismount", TitleText::Clock::now());
                    }
                } else if (old) {
                    // Dismounting places the rider on top of the old vehicle.
                    motionState.ridingUid = 0;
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
                        m.yaw = motionState.pose.yaw;
                        m.pitch = motionState.pose.pitch;
                        QueueServerMotion(m);
                        javaPlay.position = {m.pos[0], m.pos[1], m.pos[2]};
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
            const bool player = eid == motionState.runtimeId || (known && e.isPlayer);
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
            if (eid == motionState.runtimeId) {
                std::lock_guard lock(statusMutex);
                std::erase_if(playerState.activeEffects, [&](const auto& e) {
                    return e.id == effect;
                });
                playerState.activeEffects.push_back(
                    {effect, amp, duration, static_cast<uint64_t>(motionState.authTick), false, particles});
            }
            return true;
        }
        case 0x1e: {
            auto eid = in.Var();
            auto effect = in.U8();
            if (in.ok && eid == motionState.runtimeId) {
                std::lock_guard lock(statusMutex);
                std::erase_if(playerState.activeEffects, [&](const auto& e) {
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
            std::lock_guard lock(statusMutex);
            playerState.vitals.level = level;
            playerState.vitals.xpProgress = progress;
            return true;
        }
        case 0x20: {
            auto eid = in.Var();
            auto count = javaPlay.modern ? in.Var() : in.U32();
            if (!in.ok || count > in.Remaining() / 10)
                return false;
            for (uint32_t i = 0; i < count; i++) {
                auto name = in.String(javaPlay.modern ? 32767 * 4 : 64 * 4);
                if (javaPlay.modern) {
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
                    if (eid == motionState.runtimeId && name == "generic.movementSpeed" &&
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
                if (eid == motionState.runtimeId && name == "generic.movementSpeed") {
                    std::lock_guard lock(playerState.attrMutex);
                    if (std::isfinite(sprintMult)) {
                        javaPlay.movementAttribute = {value, sprintMult};
                        playerState.ownAttributes["minecraft:movement"] =
                            static_cast<float>(std::clamp(value, 0.0, 1024.0));
                    }
                } else if (javaPlay.modern && eid != motionState.runtimeId &&
                           name == "minecraft:generic.knockback_resistance") {
                    entities.SetJavaKnockbackResistance(eid, value);
                } else if (javaPlay.modern && eid == motionState.runtimeId &&
                           name == "minecraft:generic.attack_speed") {
                    std::lock_guard lock(playerState.attrMutex);
                    javaPlay.attack1201.speed = std::clamp(value, 0.0, 1024.0);
                } else if (IsJava1122() && eid == motionState.runtimeId && name == "generic.attackSpeed") {
                    std::lock_guard lock(playerState.attrMutex);
                    javaPlay.attackCooldown.speed = std::clamp(value, 0.0, 1024.0);
                } else if (eid == motionState.runtimeId && name == "generic.maxHealth") {
                    std::lock_guard lock(statusMutex);
                    playerState.vitals.maxHealth = static_cast<float>(std::clamp(value, 1.0, 1024.0));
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
