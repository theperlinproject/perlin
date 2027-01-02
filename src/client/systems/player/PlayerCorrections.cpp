#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/mods/ActorWatch.hpp"
#include "client/systems/player/MovementState.hpp"
#include "client/systems/player/correction/AttributeCorrection.hpp"
#include "client/systems/player/correction/EffectCorrection.hpp"
#include "client/systems/player/correction/MovementFlagCorrection.hpp"
#include "client/systems/player/correction/PositionCorrection.hpp"
#include "client/systems/player/correction/Replay.hpp"
#include "client/systems/player/system/java/SprintSystem.hpp"

#include "client/systems/blocks/BlockCollision.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>

namespace perlin {
    using namespace player_movement;

    namespace {
        float CameraYaw(float bedrockYaw) {
            return bedrockYaw + 90.0f;
        }

        void LogMismatch(const Level& level, const movement::PredictedTick& r,
                         const session::ServerMotion& server) {
            const auto& before = r.before.get<physics::State>();
            const auto& after = r.after.get<physics::State>();
            const auto& move = r.orders.get<physics::MoveVector>();
            const int x = static_cast<int>(std::floor(before.x)), z = static_cast<int>(std::floor(before.z));
            const int y = static_cast<int>(std::floor(before.y - 0.001));
            const auto name = [&](int dx, int dy, int dz) {
                return BlockRegistry::Instance().Name(level.GetBlock(x + dx, y + dy, z + dz));
            };
            std::ostringstream line;
            line << std::setprecision(std::numeric_limits<double>::max_digits10);
            line << "[move] mismatch tick=" << server.tick << " ours=(" << after.x << "," << after.y << ","
                 << after.z << ") server=(" << server.pos[0] << "," << server.pos[1] << "," << server.pos[2]
                 << ") vel ours=(" << after.vx << "," << after.vy << "," << after.vz << ") server=("
                 << server.velocity[0] << "," << server.velocity[1] << "," << server.velocity[2]
                 << ") ground ours=" << after.onGround << " server=" << server.onGround
                 << " fwd=" << move.forward << " strafe=" << move.strafe
                 << " jump=" << r.orders.get<movement::JumpInput>().held
                 << " sprint=" << r.orders.has<movement::Sprinting>()
                 << " sneak=" << r.orders.get<movement::SneakInput>().held << " feet=" << name(0, 1, 0)
                 << " under=" << name(0, 0, 0) << " east=" << name(1, 1, 0) << " west=" << name(-1, 1, 0)
                 << " north=" << name(0, 1, -1) << " south=" << name(0, 1, 1) << " before=(" << before.x
                 << "," << before.y << "," << before.z << ") beforeVel=(" << before.vx << "," << before.vy
                 << "," << before.vz << ") yaw=" << r.yaw
                 << " speed=" << r.orders.get<physics::Attributes>().speed
                 << " pitch=" << r.orders.get<movement::Look>().pitch
                 << " lookY=" << r.orders.get<movement::LookHeight>().y;
            const auto flag = [&line](const char* what, bool on) {
                if (on)
                    line << ' ' << what;
            };
            flag("flying", r.orders.has<movement::Flying>());
            flag("wasFlying", r.orders.has<movement::WasFlying>());
            flag("gliding", r.orders.has<movement::Gliding>());
            flag("swimming", r.orders.has<movement::Swimming>());
            flag("crawling", r.orders.has<movement::Crawling>());
            flag("lowCeiling", r.orders.has<movement::ForcedSneak>());
            flag("wasInWater", before.inWater);
            flag("inWater", after.inWater);
            if (r.before.has<movement::StuckInBlock>())
                line << " stuck=" << r.before.get<movement::StuckInBlock>().multiplier.y;
            std::cout << line.str() << std::endl;
        }
    }

    namespace player_movement {
        float BedrockPitch(float cameraPitch) {
            return -cameraPitch;
        }
    }

    void LocalPlayer::ApplyAttributeUpdates(GameSession& session) {
        const auto correction = movement::correctAttributes(
            history, upcoming, session.Player().TakeAttributeUpdates(), session.Movement().LastAuthTick());
        for (const auto& change : correction.changes)
            session.Player().ApplyAttributeUpdate(change);
        ReplayFrom(session, correction.firstReplayed);
    }

    void LocalPlayer::ApplyEffectUpdates(GameSession& session) {
        ReplayFrom(session, movement::correctEffects(history, upcoming, session.Player().TakeEffectUpdates(),
                                                     session.Movement().LastAuthTick()));
    }

    void LocalPlayer::ApplyMovementEffectUpdates(GameSession& session) {
        ReplayFrom(session, movement::correctMovementEffects(history, upcoming,
                                                             session.Player().TakeMovementEffects()));
    }

    void LocalPlayer::SyncFreeze(GameSession& session) {
        for (const auto& update : session.Player().TakeFreezeUpdates())
            freezeStrength = movement::correctFreeze(history, update, freezeStrength);
    }

    void LocalPlayer::ApplyMovementFlagUpdates(GameSession& session) {
        size_t first = history.ticks.size();
        for (auto update : session.Player().TakeMovementFlagUpdates()) {
            if (session.World().betaWorld) {
                update.sprinting = update.swimming = update.gliding = false;
                update.crawling = false;
            }
            const auto correction =
                movement::correctMovementFlags(history, session.Movement().rewindHistorySize, update,
                                               {Sprinting(), Gliding(), Swimming(), Crawling()}, state);
            if (correction.sprinting) {
                SetSprinting(*correction.sprinting);
                session.Player().movementState.sprinting = *correction.sprinting;
            }
            if (correction.gliding)
                SetGliding(*correction.gliding);
            if (correction.swimming)
                movement::setFlag<movement::Swimming>(actors, self, *correction.swimming);
            if (correction.crawling)
                movement::setFlag<movement::Crawling>(actors, self, *correction.crawling);
            first = std::min(first, correction.firstReplayed);
        }
        ReplayFrom(session, first);
    }

    void LocalPlayer::ApplyBodySizeUpdates(GameSession& session) {
        for (const auto& update : session.Player().TakeBodySizeUpdates()) {
            const auto correction =
                movement::correctBodySize(history, session.Movement().rewindHistorySize, update);
            ReplayFrom(session, correction.firstReplayed);
            if (correction.applies) {
                actors.emplace_or_replace<movement::GivenSize>(self, update.width, update.height);
                state.bodySize = {update.width, update.height};
                state.hasBox = false;
            }
        }
    }

    void LocalPlayer::ReplayFrom(GameSession& session, size_t first) {
        if (first >= history.ticks.size())
            return;
        const LevelCollision world(session.NetLevel(), blocksPtr);
        movement::replay(history, first, history.ticks[first].before, world).restore(actors, self);
        previous = history.ticks.back().before.get<physics::State>();
        ReportPose(session);
    }

    void LocalPlayer::ReportPose(GameSession& session) const {
        session.Movement().SetPose(static_cast<float>(state.x), static_cast<float>(state.y),
                                   static_cast<float>(state.z), state.yaw, session.Movement().Pose().pitch);
    }

    void LocalPlayer::JavaAttackKnockback(java::GameSession& session) {
        ecs::system<movement::slowJavaAttacker>(actors);
        session.javaPlayer.SetSprintingAttribute(false);
    }

    void LocalPlayer::ReceiveJavaMotion(GameSession&, Camera& camera, const session::ServerMotion& motion) {
        auto& watch = mods::ActorWatch::Get();
        if (motion.hasVelocity && !motion.teleport) {
            const glm::dvec3 pushed{motion.javaVelocity[0], motion.javaVelocity[1], motion.javaVelocity[2]};
            if (!motion.javaAddVelocity || pushed != glm::dvec3(0.0))
                watch.Add(mods::note::Knockback{pushed, motion.javaAddVelocity});
            physics::java189::ApplyVelocity(
                state, {motion.javaVelocity[0], motion.javaVelocity[1], motion.javaVelocity[2]},
                motion.javaAddVelocity);
            return;
        }
        if (motion.hasRotation) {
            state.yaw = motion.yaw;
            camera.yaw = CameraYaw(motion.yaw);
            camera.pitch = -std::clamp(motion.pitch, -90.0f, 90.0f);
            javaYaw = motion.yaw;
            javaPitch = motion.pitch;
            javaCameraYaw = camera.yaw;
            javaCameraPitch = camera.pitch;
        }
        if (motion.teleport) {
            const glm::dvec3 before{state.x, state.y, state.z};
            physics::java189::ApplyPositionCorrection(state, motion.pos[0], motion.pos[1], motion.pos[2],
                                                      motion.javaRelativeAxes);
            watch.Add(mods::note::Correction{motion.tick, {state.x, state.y, state.z}, before, true});
            previous = state;
            history.ticks.clear();
            correctionOffset = {};
            ++teleportSerial;
            tickTravelDistance = 0;
        }
    }

    void LocalPlayer::ReceiveBedrockMotion(GameSession& session, Camera& camera,
                                           const session::ServerMotion& motion) {
        if (Riding())
            return;
        if (motion.stampedVelocity) {
            mods::ActorWatch::Get().Add(
                mods::note::Knockback{{motion.velocity[0], motion.velocity[1], motion.velocity[2]}});
            ReplayFrom(session,
                       movement::correctMotion(
                           history, upcoming, session.Movement().rewindHistorySize,
                           {motion.tick, {motion.velocity[0], motion.velocity[1], motion.velocity[2]}}));
            return;
        }
        if (motion.plainMove) {
            FollowServer(motion);
            camera.yaw = CameraYaw(motion.yaw);
            camera.pitch = std::clamp(BedrockPitch(motion.pitch), -Camera::kPitchLimit, Camera::kPitchLimit);
            return;
        }
        const bool replayed =
            motion.correction ? CorrectPosition(session, motion) : ReplayTeleport(session, motion);
        if (!replayed) {
            if (motion.poseChanged)
                MoveNow(session, motion);
            if (motion.hasVelocity) {
                if (!motion.teleport && !motion.correction)
                    mods::ActorWatch::Get().Add(
                        mods::note::Knockback{{motion.velocity[0], motion.velocity[1], motion.velocity[2]}});
                state.vx = motion.velocity[0];
                state.vy = motion.velocity[1];
                state.vz = motion.velocity[2];
            }
        }
        if (motion.hasRotation) {
            // OnlyHeadRot carries the last tick's body yaw, which can predate this frame's mouse input.
            if (motion.poseChanged)
                camera.yaw = CameraYaw(motion.yaw);
            camera.pitch = std::clamp(BedrockPitch(motion.pitch), -Camera::kPitchLimit, Camera::kPitchLimit);
        }
    }

    // A short teleport that the server placed in our history keeps the ticks after it.
    bool LocalPlayer::ReplayTeleport(GameSession& session, const session::ServerMotion& motion) {
        constexpr float kReplayedDistance = 16.0f;
        if (!motion.teleport || !motion.filterTravel || motion.tick == 0 || history.ticks.empty() ||
            motion.tick < history.ticks.front().tick)
            return false;
        const float dx = static_cast<float>(motion.pos[0]) - static_cast<float>(state.x);
        const float dy = static_cast<float>(motion.pos[1]) - static_cast<float>(state.y);
        const float dz = static_cast<float>(motion.pos[2]) - static_cast<float>(state.z);
        if (!(std::sqrt(dx * dx + dy * dy + dz * dz) < kReplayedDistance))
            return false;
        mods::ActorWatch::Get().Add(mods::note::Correction{
            motion.tick, {motion.pos[0], motion.pos[1], motion.pos[2]}, {state.x, state.y, state.z}, true});
        const size_t first = movement::insertTeleport(history, upcoming, motion);
        if (first < history.ticks.size())
            ++teleportSerial;
        ReplayFrom(session, first);
        return true;
    }

    bool LocalPlayer::CorrectPosition(GameSession& session, const session::ServerMotion& motion) {
        if (upcoming.lastTeleport && motion.tick > *upcoming.lastTeleport)
            actors.remove<movement::HeldByTeleport>(self);
        auto* predicted = history.rewind(motion.tick);
        if (!predicted)
            return false;
        if (!movement::agrees(predicted->after.get<physics::State>(), motion)) {
            ++correctionReplays;
            constexpr int kLogged = 400;
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG") || correctionReplays <= kLogged ||
                correctionReplays % 100 == 0)
                LogMismatch(session.NetLevel(), *predicted, motion);
            const auto& ours = predicted->after.get<physics::State>();
            mods::ActorWatch::Get().Add(mods::note::Correction{
                motion.tick, {motion.pos[0], motion.pos[1], motion.pos[2]}, {ours.x, ours.y, ours.z}});
            const physics::State shown = state, shownPrevious = previous;
            movement::place(predicted->after.edit<physics::State>(), motion);
            const LevelCollision world(session.NetLevel(), blocksPtr);
            movement::replay(history, 1, predicted->after, world).restore(actors, self);
            previous = history.ticks.size() > 1 ? history.ticks.back().before.get<physics::State>() : state;
            correctionOffset.Correct(
                {shown.x - state.x, shown.y - state.y, shown.z - state.z},
                {shownPrevious.x - previous.x, shownPrevious.y - previous.y, shownPrevious.z - previous.z},
                {state.vx, state.vy, state.vz});
            ReportPose(session);
        }
        history.ticks.pop_front();
        return true;
    }

    void LocalPlayer::FollowServer(const session::ServerMotion& motion) {
        previous = state;
        state.hasBox = false;
        state.x = motion.pos[0];
        state.y = motion.pos[1];
        state.z = motion.pos[2];
        state.yaw = motion.yaw;
        state.onGround = motion.onGround;
        if (!history.ticks.empty()) {
            auto& predicted = history.ticks.back().after.edit<physics::State>();
            predicted.hasBox = false;
            predicted.x = state.x;
            predicted.y = state.y;
            predicted.z = state.z;
            predicted.onGround = state.onGround;
        }
    }

    void LocalPlayer::MoveNow(GameSession& session, const session::ServerMotion& motion) {
        if (motion.teleport && !motion.filterTravel)
            WatchPlacement(motion);
        if (!motion.teleport && !motion.correction) {
            state.hasBox = false;
            state.horizontalCollision = state.horizontalCollisionX = state.horizontalCollisionZ = false;
            state.verticalCollision = state.collision = false;
        }
        mods::ActorWatch::Get().Add(mods::note::Correction{motion.tick,
                                                           {motion.pos[0], motion.pos[1], motion.pos[2]},
                                                           {state.x, state.y, state.z},
                                                           motion.teleport});
        state.x = motion.pos[0];
        state.y = motion.pos[1];
        state.z = motion.pos[2];
        state.onGround = motion.onGround;
        previous = state;
        tickTravelDistance = 0.0;
        accumulator = 0.0;
        history.ticks.clear();
        correctionOffset = {};
        if (motion.teleport) {
            ++teleportSerial;
            upcoming.lastTeleport = motion.tick ? motion.tick : session.Movement().LastAuthTick();
            upcoming.motion.clear();
            upcoming.teleports.clear();
            movement::setFlag<movement::HeldByTeleport>(actors, self, motion.filterTravel);
            state.vx = state.vy = state.vz = 0;
        }
    }
}
