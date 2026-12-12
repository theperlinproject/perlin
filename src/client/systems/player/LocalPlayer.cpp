#include "client/systems/player/LocalPlayer.hpp"

#include "client/systems/blocks/BlockCollision.hpp"
#include "world/movement/PerlinPowderSnow.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "network/java/JavaMovement.hpp"
#include "world/movement/java/1.12.2/Physics.hpp"
#include "world/movement/PerlinScaffolding.hpp"
#include "world/movement/PerlinSineTable.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "protocol/Packets.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/bedrock/PlayerConstants.hpp"
#include "util/Env.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>
#include <utility>
#include "util/Log.hpp"

namespace perlin {
    namespace {
        constexpr int kMaxTicksPerFrame = 5;
    }
    namespace {

        bool HorseFamily(const std::string& type) {
            return type == "minecraft:horse" || type == "minecraft:donkey" || type == "minecraft:mule" ||
                   type == "minecraft:skeleton_horse" || type == "minecraft:zombie_horse";
        }

        std::optional<float> EntityAttribute(const entity::Entity& e, const char* name) {
            const auto it = e.attributes.find(name);
            if (it == e.attributes.end())
                return std::nullopt;
            return it->second.value;
        }
    }

    bool LocalPlayer::TickVehicle(GameSession& session, float forward, float strafe, bool jump,
                                  float riderPitch, const physics::World& world) {
        rideSeatKnown = false;
        const int64_t uid = session.Movement().RidingUid();
        entity::Entity vehicle;
        const bool riding = rideLock && uid != 0 && session.Entities().FindUnique(uid, vehicle);
        const bool driver = riding && session.Movement().RidingAsDriver();

        const bool drivingBoat = driver && vehicle.type.contains("boat");

        const bool drivingHorse = driver && HorseFamily(vehicle.type) &&
                                  (vehicle.flags & proto::FlagsMetadataFlags1::Tamed) != 0 &&
                                  (vehicle.flags & proto::FlagsMetadataFlags1::Saddled) != 0;
        if (!drivingBoat && boatActive) {
            boatActive = false;
            boatHistory.clear();
            session.SetPredictedVehicle(0);
        }
        if (!drivingHorse && horseActive) {
            horseActive = false;
            horseHistory.clear();
            session.SetPredictedVehicle(0);
        }
        const physics::MoveVector move = physics::ProcessMoveInput(forward, strafe, false, false);
        if (drivingBoat) {
            if (!boatActive || boatUid != uid) {
                boat = {};
                boat.x = static_cast<float>(vehicle.pos.x);
                boat.y = static_cast<float>(vehicle.pos.y);
                boat.z = static_cast<float>(vehicle.pos.z);
                boat.pitch = vehicle.pitch;
                boat.yaw = vehicle.yaw;
                if (vehicle.boxWidth > 0.0f && vehicle.boxHeight > 0.0f) {
                    boat.width = vehicle.boxWidth;
                    boat.height = vehicle.boxHeight;
                }
                boat.onGround = vehicle.onGround;
                boatActive = true;
                boatUid = uid;
                boatRuntime = vehicle.runtimeId;
                boatHistory.clear();
                session.SetPredictedVehicle(boatRuntime);
            }
            physics::vehicle::BoatInput in;
            in.controlled = true;
            in.moveX = -move.strafe;
            in.moveZ = move.forward;
            boat.leashed = (vehicle.flags & proto::FlagsMetadataFlags1::Leashed) != 0;
            physics::vehicle::TickBoat(boat, in, physics::vehicle::Buoyancy{}, world);
            boatHistory.push_back({0, in, boat});
            while (boatHistory.size() > 200)
                boatHistory.pop_front();
            session.Entities().Move(boatRuntime, {boat.x, boat.y, boat.z}, boat.pitch, boat.yaw, boat.yaw,
                                    boat.onGround);
            vehicle.pos = {boat.x, boat.y, boat.z};
            vehicle.yaw = boat.yaw;
        }
        if (drivingHorse) {
            if (!horseActive || horseUid != uid) {
                horse = {};

                const float width =
                    vehicle.boxWidth > 0.0f && vehicle.boxHeight > 0.0f ? vehicle.boxWidth : 1.4f;
                const float height =
                    vehicle.boxWidth > 0.0f && vehicle.boxHeight > 0.0f ? vehicle.boxHeight : 1.6f;
                horse.state.mobSize = std::array<float, 2>{width, height};
                horse.state.collisionHeight = height;
                horse.state.x = static_cast<float>(vehicle.pos.x);
                horse.state.y = static_cast<float>(vehicle.pos.y);
                horse.state.z = static_cast<float>(vehicle.pos.z);
                horse.state.onGround = vehicle.onGround;
                horse.pitch = horse.previousPitch = vehicle.pitch;
                horse.yaw = horse.previousYaw = vehicle.yaw;
                horse.state.yaw = vehicle.yaw;
                horseActive = true;
                horseUid = uid;
                horseRuntime = vehicle.runtimeId;
                horseHistory.clear();
                session.SetPredictedVehicle(horseRuntime);
            }
            physics::vehicle::HorseInput in;
            in.forward = move.forward;
            in.strafe = move.strafe;
            in.riderYaw = state.yaw;
            in.riderPitch = riderPitch;
            in.jumpHeld = jump;
            in.movement = EntityAttribute(vehicle, "minecraft:movement").value_or(0.1f);
            in.jumpStrength = EntityAttribute(vehicle, "minecraft:horse.jump_strength");
            in.underwaterMovement = EntityAttribute(vehicle, "minecraft:underwater_movement").value_or(0.02f);
            in.lavaMovement = EntityAttribute(vehicle, "minecraft:lava_movement").value_or(0.02f);
            in.canPowerJump = (vehicle.flags & proto::FlagsMetadataFlags1::CanPowerJump) != 0;
            in.hasGravity = (vehicle.flags & proto::FlagsMetadataFlags1::AffectedByGravity) != 0;
            in.canClimb = (vehicle.flags & proto::FlagsMetadataFlags1::CanClimb) != 0;
            in.wallClimbing = (vehicle.flags & proto::FlagsMetadataFlags1::Wallclimbing) != 0;
            physics::vehicle::TickHorse(horse, in, world);
            horseHistory.push_back({0, in, horse});
            while (horseHistory.size() > 200)
                horseHistory.pop_front();
            const auto& h = horse.state;
            session.Entities().Move(horseRuntime, {h.x, h.y, h.z}, horse.pitch, horse.yaw, horse.yaw,
                                    h.onGround);
            vehicle.pos = {h.x, h.y, h.z};
            vehicle.yaw = horse.yaw;
        }
        if (!riding)
            return false;
        if (const auto seat = session.OwnSeatOffset()) {

            const float angle = vehicle.yaw * -0.017453292f;
            const float cosine = std::cos(angle), sine = std::sin(angle);
            const float sx = (*seat)[0], sy = (*seat)[1], sz = (*seat)[2];
            rideX = (sz * sine + sx * cosine) + static_cast<float>(vehicle.pos.x);
            rideY = static_cast<double>(sy + static_cast<float>(vehicle.pos.y)) - physics::kStandEye;
            rideZ = (sz * cosine - sx * sine) + static_cast<float>(vehicle.pos.z);
            rideSeatKnown = true;
        }
        return drivingBoat || drivingHorse;
    }

    void LocalPlayer::ApplyVehicleCorrections(GameSession& session) {
        GameSession::VehicleCorrection c;
        const auto sq = [](float a, float b) {
            const float d = a - b;
            return d * d;
        };

        const auto mismatch = [&](float x, float y, float z, float vx, float vy, float vz, float pitch,
                                  float yaw, bool onGround, std::optional<float> angularVelocity) {
            const float posErr = sq(c.pos[2], z) + (sq(c.pos[1], y) + sq(c.pos[0], x));
            const float velErr = sq(c.delta[2], vz) + (sq(c.delta[1], vy) + sq(c.delta[0], vx));
            const float rotErr = sq(c.rotation[1], yaw) + sq(c.rotation[0], pitch);
            const bool spin = c.angularVelocity && angularVelocity &&
                              !(1.0e-4f >= std::fabs(*angularVelocity - *c.angularVelocity));
            return c.onGround != onGround || posErr > 1.0e-5f || velErr > 1.0e-5f || rotErr > 1.0e-5f || spin;
        };
        while (session.TakeVehicleCorrection(c)) {

            if (boatActive) {
                while (!boatHistory.empty() && boatHistory.front().tick != 0 &&
                       boatHistory.front().tick < c.tick)
                    boatHistory.pop_front();
                if (boatHistory.empty() || boatHistory.front().tick != c.tick)
                    continue;
                auto& ours = boatHistory.front().after;
                if (!mismatch(ours.x, ours.y, ours.z, ours.vx, ours.vy, ours.vz, ours.pitch, ours.yaw,
                              ours.onGround, ours.angularVelocity))
                    continue;
                ours.x = c.pos[0];
                ours.y = c.pos[1];
                ours.z = c.pos[2];
                ours.vx = c.delta[0];
                ours.vy = c.delta[1];
                ours.vz = c.delta[2];
                ours.pitch = c.rotation[0];
                ours.yaw = c.rotation[1];
                if (c.angularVelocity)
                    ours.angularVelocity = *c.angularVelocity;
                ours.onGround = c.onGround;
                physics::vehicle::Boat replay = ours;
                LevelCollision world(session.NetLevel(), blocksPtr);
                for (size_t i = 1; i < boatHistory.size(); ++i) {
                    physics::vehicle::TickBoat(replay, boatHistory[i].input, physics::vehicle::Buoyancy{},
                                               world);
                    boatHistory[i].after = replay;
                }
                boat = replay;
                session.Entities().Move(boatRuntime, {boat.x, boat.y, boat.z}, boat.pitch, boat.yaw, boat.yaw,
                                        boat.onGround);
            } else if (horseActive) {
                while (!horseHistory.empty() && horseHistory.front().tick != 0 &&
                       horseHistory.front().tick < c.tick)
                    horseHistory.pop_front();
                if (horseHistory.empty() || horseHistory.front().tick != c.tick)
                    continue;
                auto& ours = horseHistory.front().after;
                auto& h = ours.state;

                if (!mismatch(static_cast<float>(h.x), static_cast<float>(h.y), static_cast<float>(h.z),
                              static_cast<float>(h.vx), static_cast<float>(h.vy), static_cast<float>(h.vz),
                              ours.pitch, ours.yaw, h.onGround, std::nullopt))
                    continue;
                h.x = c.pos[0];
                h.y = c.pos[1];
                h.z = c.pos[2];
                h.vx = c.delta[0];
                h.vy = c.delta[1];
                h.vz = c.delta[2];
                ours.pitch = c.rotation[0];
                ours.yaw = c.rotation[1];
                h.yaw = ours.yaw;
                h.onGround = c.onGround;
                h.hasBox = false;
                physics::vehicle::Horse replay = ours;
                LevelCollision world(session.NetLevel(), blocksPtr);
                for (size_t i = 1; i < horseHistory.size(); ++i) {
                    physics::vehicle::TickHorse(replay, horseHistory[i].input, world);
                    horseHistory[i].after = replay;
                }
                horse = replay;
                const auto& r = horse.state;
                session.Entities().Move(horseRuntime, {r.x, r.y, r.z}, horse.pitch, horse.yaw, horse.yaw,
                                        r.onGround);
            }
        }
    }

    void LocalPlayer::ModMotion(bool add, double x, double y, double z, bool ax, bool ay, bool az) {
        std::lock_guard lock(modMutex);
        if (modQueue.size() < 256)
            modQueue.push_back({false, add, false, ax, ay, az, x, y, z});
    }

    void LocalPlayer::ModTeleport(double x, double y, double z, bool keepVelocity) {
        std::lock_guard lock(modMutex);
        if (modQueue.size() < 256)
            modQueue.push_back({true, false, keepVelocity, true, true, true, x, y, z});
    }

    void LocalPlayer::ApplyModCommands() {
        std::vector<ModCommand> list;
        {
            std::lock_guard lock(modMutex);
            list.swap(modQueue);
        }
        for (const ModCommand& c : list) {
            if (c.teleport) {
                ++teleportSerial;
                tickTravelDistance = 0.0;
                state.x = c.x;
                state.y = c.y;
                state.z = c.z;
                state.hasBox = false;
                if (!c.keep)
                    state.vx = state.vy = state.vz = 0.0;
                previous = state;
                history.clear();
                continue;
            }
            if (c.ax)
                state.vx = c.add ? state.vx + c.x : c.x;
            if (c.ay)
                state.vy = c.add ? state.vy + c.y : c.y;
            if (c.az)
                state.vz = c.add ? state.vz + c.z : c.z;
        }
    }

    void LocalPlayer::Update(GameSession& session, InputManager& input, Camera& camera,
                             const BlockLibrary& blocks, float dt, const BeforeTick& beforeTick) {
        GameSession::PlayerPose pose = session.Movement().Pose();
        if (!pose.known)
            return;

        if (const uint64_t world = session.World().Serial(); world != worldSeen) {
            worldSeen = world;
            initialised = false;
            tickTravelDistance = 0.0;
            fov.Reset();
            history.clear();
            futureMotion.clear();
            futureTeleports.clear();
            futureEffectUpdates.clear();
            futureAttributeUpdates.clear();
            accumulator = 0.0;
            correctionOffset = {};
        }
        if (!initialised) {
            javaBoatRuntime = 0;
            state = {};
            state.x = pose.x;
            state.y = pose.y;
            state.z = pose.z;
            if (session.IsJava()) {
                auto position = session.javaPlayer.Position();
                state.x = position[0];
                state.y = position[1];
                state.z = position[2];
                sprinting = sneaking = swimming = crawling = gliding = false;
                jumpHeld = sprintHeld = sneakHeld = prevForwardHigh = prevSneakInput = false;
                sprintTapTicks = flyTapTicks = javaSprintTicks = 0;
            }
            previous = state;
            initialised = true;
            flying = session.Player().IsFlying();
        }
        blocksPtr = &blocks;
        if (sneakToggle) {
            if (input.Pressed(Action::Sneak))
                sneakLatch = !sneakLatch;
        } else {
            sneakLatch = false;
        }
        if (sprintToggle) {
            if (input.Pressed(Action::Sprint))
                sprintLatch = !sprintLatch;
        } else {
            sprintLatch = false;
        }
        if (session.Player().Sleeping() ||
            (replayDimension && *replayDimension != session.World().DimensionId()))
            history.clear();
        if (rideLock) {
            history.clear();
            ApplyAttributeUpdates(session);
            session.TakeEffectUpdates();
            futureMotion.clear();
            futureTeleports.clear();
            GameSession::ServerMotion ignored;
            while (session.TakeServerMotion(ignored)) {
                if (session.IsJava())
                    ApplyServerMotion(session, camera, ignored);
            }
            history.clear();
            ApplyVehicleCorrections(session);
        } else {
            ApplyAttributeUpdates(session);
            ApplyEffectUpdates(session);
            ApplyMovementEffectUpdates(session);
            GameSession::ServerMotion motion;
            while (session.TakeServerMotion(motion))
                ApplyServerMotion(session, camera, motion);
            ApplyVehicleCorrections(session);
        }
        SyncFreeze(session);
        ApplyModCommands();

        const auto now = std::chrono::steady_clock::now();
        const bool spectator = session.NoClip() || session.Spectator();
        if (spectator) {
            if (!flying) {
                flying = true;
                // Java spectators are already flying (GameType.configurePlayerCapabilities);
                // EntityPlayerSP only sends abilities when that flag was clear.
                sendStartFlying = !session.IsJava() || !session.Player().IsFlying();
            }
        } else if (flying && !session.Player().MayFly() && !session.IsJava()) {
            flying = false;
            sendStopFlying = true;
        }
        if (flyPending &&
            (session.Player().IsFlying() == flying || now - flyPendingAt > std::chrono::milliseconds(750)))
            flyPending = false;

        const bool abilitiesSent = session.Player().AbilitiesSeq() != abilitiesSeq;
        abilitiesSeq = session.Player().AbilitiesSeq();
        if ((session.IsJava() || !flyPending) &&
            (abilitiesSent || session.Player().IsFlying() != serverFlying)) {
            serverFlying = session.Player().IsFlying();
            if (serverFlying && session.Player().MayFly() && !flying) {
                flying = true;
            } else if (!serverFlying && flying && !spectator) {
                flying = false;
            }
        }
        LevelCollision world(session.NetLevel(), &blocks);
        int javaTicks = 0;
        const bool javaMode = session.IsJava();
        if (!session.Loading().Initialized()) {
            accumulator = 0.0;
            previous = state;
        } else if (javaMode) {
            javaTicks = physics::java189::AdvanceTickClock(accumulator, dt);
        } else {
            accumulator += std::min(dt, 0.1f);
        }
        int ticks = 0;
        while (javaMode ? javaTicks-- > 0 : accumulator >= physics::kTickSeconds) {
            if (!javaMode) {
                accumulator -= physics::kTickSeconds;
                if (++ticks > kMaxTicksPerFrame) {
                    accumulator = 0.0;
                    break;
                }
            }
            input.SetControlTick(tickCounter);
            session.Entities().TickInterpolation();
            Tick(session, input, camera, world, beforeTick);
            correctionOffset.Tick();
            if (forcedYaw)
                camera.yaw = *forcedYaw;
            if (forcedPitch)
                camera.pitch = *forcedPitch;

            const float standEye =
                static_cast<float>(session.IsJava() ? physics::java189::kEyeHeight : physics::kStandEye);

            const float javaSneakEye =
                session.ServerProtocol() == 763 ? 1.27f : physics::java189::kSneakEyeHeight;

            const float targetEye =
                rideLock ? (rideSeatKnown ? standEye : 1.2f)
                : session.IsJava1122()
                    ? physics::java1122::EyeHeight(state, sneaking, session.Player().Sleeping(), gliding)
                : (crawling || gliding || swimming || state.spinAttack)
                    ? static_cast<float>(physics::kCrawlEye)
                : sneaking ? static_cast<float>(session.IsJava() ? javaSneakEye : physics::kSneakEye)
                : session.Player().Sleeping() ? static_cast<float>(physics::kSleepEye)
                                              : standEye;
            eyeDropPrevious = eyeDrop;
            eyeDrop =
                session.IsJava() ? standEye - targetEye : (standEye - targetEye - eyeDrop) * 0.5f + eyeDrop;
        }

        if (placement.active) {
            if (tickCounter - placement.tick > 400) {
                placement.active = false;
            } else if (state.y < placement.y - 2.5) {
                placement.active = false;

                const Level& level = session.NetLevel();
                const int bx = static_cast<int>(std::floor(placement.x));
                const int bz = static_cast<int>(std::floor(placement.z));
                Log("spawn", "placed at ({},{},{}), {} ticks later at ({},{},{}): column below the placement",
                    placement.x, placement.y, placement.z, tickCounter - placement.tick, state.x, state.y,
                    state.z);
                for (int dy = 0; dy >= -3; dy--) {
                    const int by = static_cast<int>(std::floor(placement.y)) + dy;
                    bool loaded = false;
                    const uint16_t id = level.GetBlock(bx, by, bz, loaded);
                    const auto shape = world.Query(bx, by, bz);
                    Log("spawn", "  y={} loaded={} block='{}' collision boxes={}", by, loaded,
                        BlockPalette::Instance().Name(id), shape.boxes.size());
                }
            }
        }

        const double t = std::clamp(accumulator / physics::kTickSeconds, 0.0, 1.0);
        const double x = previous.x + (state.x - previous.x) * t;
        const double y = previous.y + (state.y - previous.y) * t;
        const double z = previous.z + (state.z - previous.z) * t;
        eyeOffset =
            static_cast<float>(session.IsJava() ? physics::java189::kEyeHeight : physics::kStandEye) -
            (session.IsJava() ? eyeDrop
                              : eyeDropPrevious + (eyeDrop - eyeDropPrevious) * static_cast<float>(t));
        const glm::dvec3 offset = correctionOffset.Sample(t);
        camera.x = static_cast<float>(x + offset.x);
        camera.y = static_cast<float>(y + offset.y) + eyeOffset;
        camera.z = static_cast<float>(z + offset.z);
    }
}
