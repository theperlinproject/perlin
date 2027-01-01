#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/player/component/bedrock/FlightForbidden.hpp"
#include "client/systems/player/component/shared/FlightRequest.hpp"
#include "client/systems/player/component/shared/FlightTap.hpp"
#include "client/systems/player/component/shared/Spectator.hpp"
#include "client/systems/player/system/bedrock/MovementTick.hpp"
#include "client/systems/player/system/java/MovementTick.hpp"

#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "world/movement/PowderSnow.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "network/java/JavaMovement.hpp"
#include "world/movement/java/1.12.2/Physics.hpp"
#include "world/movement/Scaffolding.hpp"
#include "world/movement/SineTable.hpp"
#include "world/movement/StatusEffect.hpp"
#include "protocol/Packets.hpp"
#include "world/level/block/Blocks.hpp"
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
                history.ticks.clear();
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

    const LocalPlayer::Version LocalPlayer::bedrockVersion{
        &LocalPlayer::TickBedrock, &LocalPlayer::ReceiveBedrockMotion, &movement::bedrockMovement};
    LocalPlayer::Version LocalPlayer::javaVersion(java::Version version) {
        return {&LocalPlayer::TickJava, &LocalPlayer::ReceiveJavaMotion, &movement::javaMovement(version)};
    }

    void LocalPlayer::EnterWorld(GameSession& session, Camera& camera, const BlockLibrary& blocks) {
        const auto pose = session.Movement().Pose();
        history.ticks.clear();
        upcoming = {};
        SteerVehicle(session.Entities(), nullptr, {});
        drawnLook.reset();
        accumulator = 0.0;
        tickTravelDistance = 0.0;
        correctionOffset = {};
        fov.Reset();
        movement::resetBody(actors, self);
        actors.remove<movement::GivenSize>(self);
        state.x = pose.x;
        state.y = pose.y;
        state.z = pose.z;
        version = bedrockVersion;
        if (session.gameEdition() == SessionEdition::Java) {
            version = javaVersion(static_cast<java::Version>(session.Connection().Protocol()));
            EnterJavaWorld(java::Of(session), camera, blocks);
        }
        previous = state;
        movement::setFlag<movement::Flying>(actors, self, session.Player().IsFlying());
        actors.remove<movement::FlightRequest>(self);
    }

    void LocalPlayer::EnterJavaWorld(java::GameSession& session, Camera& camera, const BlockLibrary& blocks) {
        const auto pose = session.Movement().Pose();
        const auto position = session.javaPlayer.Position();
        state.x = position[0];
        state.y = position[1];
        state.z = position[2];
        actors.remove<movement::Sprinting, movement::Sneaking, movement::Swimming, movement::Crawling,
                      movement::FlightTap>(self);
        SetGliding(false);
        ResetJavaMovement();
        if (session.javaPlayer.AwaitingSpawn()) {
            // Entity.preparePlayerToSpawn moves the new player up to the first free space.
            const LevelCollision level(session.NetLevel(), &blocks);
            while (state.y > 0.0 && state.y < 256.0 &&
                   physics::java189::AnyCollision(level, physics::java189::Body(state)))
                ++state.y;
            javaYaw = pose.yaw;
            javaPitch = pose.pitch;
            camera.yaw = javaCameraYaw = pose.yaw + 90.0f;
            camera.pitch = javaCameraPitch = -pose.pitch;
        }
        javaHeadYaw = 0.0f;
    }

    void LocalPlayer::ReadToggles(const InputManager& input) {
        sneakLatch = sneakToggle && sneakLatch != input.Pressed(Action::Sneak);
        sprintLatch = sprintToggle && sprintLatch != input.Pressed(Action::Sprint);
    }

    void LocalPlayer::ReceiveUpdates(GameSession& session, Camera& camera) {
        if (Riding() || session.Player().Sleeping() ||
            (replayDimension && *replayDimension != session.World().DimensionId()))
            history.ticks.clear();
        ApplyAttributeUpdates(session);
        if (Riding()) {
            session.Player().TakeEffectUpdates();
            session.Player().TakeMovementFlagUpdates();
            session.Player().TakeBodySizeUpdates();
            upcoming.motion.clear();
            upcoming.teleports.clear();
        } else {
            ApplyEffectUpdates(session);
            ApplyMovementEffectUpdates(session);
            ApplyMovementFlagUpdates(session);
        }
        session::ServerMotion motion;
        while (session.Movement().TakeServerMotion(motion))
            (this->*version.receive)(session, camera, motion);
        ApplyBodySizeUpdates(session);
        ApplyVehicleCorrections(session);
        SyncFreeze(session);
        ApplyModCommands();
        ApplyAbilityUpdates(session);
    }

    void LocalPlayer::Update(GameSession& session, InputManager& input, Camera& camera,
                             const BlockLibrary& blocks, float dt, const BeforeTick& beforeTick) {
        if (!session.Movement().Pose().known)
            return;
        if (const uint64_t world = session.World().Serial(); worldSeen != world) {
            worldSeen = world;
            EnterWorld(session, camera, blocks);
        }
        blocksPtr = &blocks;
        ReadToggles(input);
        ReceiveUpdates(session, camera);

        const session::VersionRules& rules = session.Rules();
        const bool inWorld = session.PlayerInWorld();
        int due = inWorld || rules.ticksBeforeSpawn ? rules.dueTicks(accumulator, dt) : 0;
        if (!inWorld) {
            if (!rules.ticksBeforeSpawn)
                accumulator = 0.0;
            session.Movement().authTick += static_cast<uint64_t>(std::exchange(due, 0));
            previous = state;
        }
        if (due > 0 || placement) {
            const LevelCollision world(session.NetLevel(), &blocks);
            for (; due > 0; --due) {
                input.SetControlTick(tickCounter);
                if (!rules.playerTicksFirst)
                    session.Entities().TickInterpolation();
                Tick(session, input, camera, world, beforeTick);
                if (rules.playerTicksFirst)
                    session.Entities().TickInterpolation();
                correctionOffset.Tick();
                camera.yaw = forcedYaw.value_or(camera.yaw);
                camera.pitch = forcedPitch.value_or(camera.pitch);
                eyeLevel.Tick(rules.standingEye - SeatedEyeHeight(session), rules.easesEyeHeight);
            }
            CheckPlacement(session.NetLevel(), world);
        }
        PlaceCamera(rules, camera);
        drawnLook = {camera.yaw, camera.pitch};
    }

    void LocalPlayer::Look(Camera& camera, LookDelta turn, float step) {
        const auto count = turnSteps.take(turn, step);
        const double lowest = std::ceil((-Camera::kPitchLimit - camera.pitch) / step);
        const double highest = std::floor((Camera::kPitchLimit - camera.pitch) / step);
        camera.Rotate(static_cast<float>(count.yaw * step),
                      static_cast<float>(std::clamp(count.pitch, lowest, highest) * step));
    }

    void LocalPlayer::PlaceCamera(const session::VersionRules& rules, Camera& camera) {
        const double t = std::clamp(accumulator / physics::kTickSeconds, 0.0, 1.0);
        const glm::dvec3 offset = correctionOffset.Sample(t);
        eyeOffset = rules.standingEye - eyeLevel.Drop(static_cast<float>(t));
        camera.Place({previous.x + (state.x - previous.x) * t + offset.x,
                      previous.y + (state.y - previous.y) * t + offset.y + eyeOffset,
                      previous.z + (state.z - previous.z) * t + offset.z});
    }

    void LocalPlayer::WatchPlacement(const session::ServerMotion& motion) {
        const glm::dvec3 at{motion.pos[0], motion.pos[1], motion.pos[2]};
        if (std::abs(at.x - state.x) + std::abs(at.y - state.y) + std::abs(at.z - state.z) > 16.0)
            placement = {at, tickCounter};
    }

    void LocalPlayer::CheckPlacement(const Level& level, const physics::World& world) {
        if (!placement)
            return;
        const auto [at, tick] = *placement;
        const bool fell = state.y < at.y - 2.5;
        if (tickCounter - tick <= 400 && !fell)
            return;
        placement.reset();
        if (tickCounter - tick > 400)
            return;
        Log("spawn", "placed at ({},{},{}), {} ticks later at ({},{},{}): column below the placement", at.x,
            at.y, at.z, tickCounter - tick, state.x, state.y, state.z);
        const glm::ivec3 cell(glm::floor(at));
        for (int y = cell.y; y >= cell.y - 3; --y) {
            bool loaded = false;
            const uint16_t id = level.GetBlock(cell.x, y, cell.z, loaded);
            Log("spawn", "  y={} loaded={} block='{}' collision boxes={}", y, loaded,
                BlockRegistry::Instance().Name(id), world.Query(cell.x, y, cell.z).boxes.size());
        }
    }

    void LocalPlayer::ApplyAbilityUpdates(const GameSession& session) {
        const auto& abilities = session.Player();
        const bool spectator = session.Spectator();
        if (abilities.AbilitiesSeq() != abilitiesSeq) {
            abilitiesSeq = abilities.AbilitiesSeq();
            const bool flying = abilities.IsFlying();
            if (flying ? abilities.MayFly() || spectator : !spectator) {
                movement::setFlag<movement::Flying>(actors, self, flying);
                actors.remove<movement::FlightRequest>(self);
            }
        }
        movement::setFlag<movement::Spectator>(actors, self, spectator);
        movement::setFlag<movement::FlightForbidden>(actors, self, !spectator && !abilities.MayFly());
        ecs::run(version.systems->permission, actors);
    }

    void LocalPlayer::ReadEquipment(const GameSession& session) {
        const auto& inventory = session.Carried().inventory;
        for (size_t i = 0; i < equipment.hotbar.size(); ++i) {
            UpdateHudItem(equipment.hotbar[i], inventory.hotbar[i]);
        }
        for (size_t i = 0; i < equipment.armor.size(); ++i) {
            UpdateHudItem(equipment.armor[i], inventory.armor[i]);
        }
        UpdateHudItem(equipment.offhand, inventory.offhand);
        equipment.selected = std::clamp(inventory.selected, 0, 8);
    }

    float LocalPlayer::SeatedEyeHeight(const GameSession& session) const {
        const auto* passenger = actors.try_get<movement::Passenger>(self);
        if (!passenger)
            return EyeHeight(session);
        return passenger->seatKnown ? session.Rules().standingEye : 1.2f;
    }

    float LocalPlayer::EyeHeight(const GameSession& session) const {
        return session.Rules().eyeHeight(state, {.sneaking = Sneaking(),
                                                 .sleeping = session.Player().Sleeping(),
                                                 .gliding = Gliding(),
                                                 .horizontal = Swimming() || Crawling() || SpinAttack()});
    }
}
