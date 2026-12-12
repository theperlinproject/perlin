#include "client/systems/player/MovementState.hpp"
#include "client/systems/player/LocalPlayer.hpp"

#include "client/systems/blocks/BlockCollision.hpp"
#include "world/movement/PerlinPowderSnow.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"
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
    using namespace player_movement;
    namespace player_movement {
        float CameraYaw(float bedrockYaw) {
            return bedrockYaw + 90.0f;
        }

        float BedrockPitch(float cameraPitch) {
            return -cameraPitch;
        }

        void ApplyMotion(physics::State& state, const std::optional<std::array<double, 3>>& motion) {
            if (!motion)
                return;
            state.vx = (*motion)[0];
            state.vy = (*motion)[1];
            state.vz = (*motion)[2];
        }

        void ApplyTeleport(physics::State& state, const std::optional<GameSession::ServerMotion>& teleport) {
            if (!teleport)
                return;
            state.x = teleport->pos[0];
            state.y = teleport->pos[1];
            state.z = teleport->pos[2];
            state.vx = state.vy = state.vz = 0;
            state.onGround = teleport->onGround;
            state.hasTeleported = teleport->filterTravel;
            state.hasBox = false;
        }

        std::optional<GameSession::EffectState>
        FindEffect(const std::vector<GameSession::EffectState>& effects, int id) {
            const auto found = std::find_if(effects.begin(), effects.end(), [id](const auto& effect) {
                return effect.id == id;
            });
            return found == effects.end() ? std::nullopt : std::optional{*found};
        }

        GameSession::EffectUpdate AgeEffectUpdate(GameSession::EffectUpdate update, uint64_t beforeTick) {
            update.duration = physics::bds::StatusEffectTicksAt(update.duration, update.tick, beforeTick);
            update.tick = beforeTick;
            return update;
        }

        GameSession::EffectUpdate EffectUpdateAt(GameSession::EffectUpdate update, uint64_t frameTick) {
            const uint64_t beforeTick = frameTick > 0 ? frameTick - 1 : 0;
            if (update.tick == 0)
                update.tick = beforeTick;
            return AgeEffectUpdate(update, beforeTick);
        }

        std::optional<GameSession::EffectState>
        MergeEffectUpdate(std::optional<GameSession::EffectState> current,
                          const GameSession::EffectUpdate& update) {
            if (!update.active)
                return std::nullopt;
            physics::bds::StatusEffectValue value{update.amplifier, update.duration, update.ambient,
                                                  update.particles};
            if (current && current->ticks != 0)
                value = physics::bds::MergeStatusEffect(
                    {current->amplifier, current->ticks, current->ambient, current->particles}, value);
            if (value.duration == 0)
                return std::nullopt;
            return GameSession::EffectState{update.id, value.amplifier, value.duration, value.ambient,
                                            value.particles};
        }

        void StoreEffect(std::vector<GameSession::EffectState>& effects, int id,
                         const std::optional<GameSession::EffectState>& value) {
            const auto found = std::find_if(effects.begin(), effects.end(), [id](const auto& effect) {
                return effect.id == id;
            });
            if (value) {
                if (found == effects.end())
                    effects.push_back(*value);
                else
                    *found = *value;
            } else if (found != effects.end()) {
                effects.erase(found);
            }
        }

        bool ApplyEffectAttribute(physics::Attributes& attributes, int id,
                                  const std::optional<GameSession::EffectState>& effect) {
            const auto assign = [](auto& target, auto value) {
                const bool changed = target != value;
                target = value;
                return changed;
            };
            switch (id) {
            case 8:
                return assign(attributes.jumpBoost, effect ? effect->amplifier + 1 : 0);
            case 24:
                return assign(attributes.levitation, effect ? effect->amplifier + 1 : 0);
            case 27:
                return assign(attributes.slowFalling, effect.has_value());
            case 33:
                return assign(attributes.weaving, effect.has_value());
            default:
                return false;
            }
        }

        size_t MovementAttributeIndex(std::string_view name) {
            if (name == "minecraft:movement")
                return 0;
            if (name == "minecraft:underwater_movement")
                return 1;
            if (name == "minecraft:lava_movement")
                return 2;
            if (name == "minecraft:air_drag_modifier")
                return 3;
            return 4;
        }

        float MovementAttributeValue(const physics::Attributes& attributes, size_t index) {
            switch (index) {
            case 0:
                return attributes.speed;
            case 1:
                return attributes.underwaterSpeed.value_or(0.02f);
            case 2:
                return attributes.lavaSpeed;
            default:
                return attributes.airDrag.value_or(0.0f);
            }
        }

        void ApplyReplayAttribute(GameSession::MovementAttributeState& movement,
                                  physics::Attributes& attributes, std::array<bool, 4>& presence,
                                  const proto::PlayerAttributesEntry& entry) {
            const size_t index = MovementAttributeIndex(entry.name);
            if (index >= presence.size())
                return;
            presence[index] = true;
            switch (index) {
            case 0:
                GameSession::ApplyMovementAttribute(movement, entry);
                break;
            case 1:
                attributes.underwaterSpeed = entry.current;
                break;
            case 2:
                attributes.lavaSpeed = entry.current;
                break;
            case 3:
                attributes.airDrag = entry.current;
                break;
            }
        }

    }
    void LocalPlayer::ApplyAttributeUpdates(GameSession& session) {
        size_t first = history.size();
        bool pendingCorrection = false;
        for (auto update : session.TakeAttributeUpdates()) {
            std::erase_if(update.attributes, [](const auto& entry) {
                return MovementAttributeIndex(entry.name) >= 4;
            });
            if (update.attributes.empty())
                continue;

            // The native listener requires a nonzero retained stamp and compares the
            // following frame. Do not invent a rewind boundary across missing input ticks.
            size_t boundary = history.size();
            bool retained = false;
            if (update.tick != 0 && update.tick != std::numeric_limits<uint64_t>::max()) {
                retained = std::ranges::any_of(history, [&](const Record& record) {
                    return record.tick == update.tick;
                });
                if (retained)
                    for (size_t i = 0; i < history.size(); ++i)
                        if (history[i].tick == update.tick + 1) {
                            boundary = i;
                            break;
                        }
            }
            size_t comparison = boundary;
            if (comparison == history.size() && retained && history.back().tick == update.tick &&
                update.tick == session.Movement().LastAuthTick())
                comparison = history.size() - 1;
            if (comparison == history.size()) {
                session.ApplyAttributeUpdate(update);
                // Keep this live boundary when an older correction later crosses it.
                // Erasure waits for an accepted input frame, just as for effect updates.
                futureAttributeUpdates.push_back(std::move(update));
                continue;
            }

            GameSession::AttributeUpdate live{update.tick, {}};
            const Record& atBoundary = history[comparison];
            for (const auto& entry : update.attributes) {
                const size_t index = MovementAttributeIndex(entry.name);
                if (pendingCorrection || !atBoundary.attributePresence[index] ||
                    entry.current != MovementAttributeValue(atBoundary.attributes, index))
                    live.attributes.push_back(entry);
            }
            // Native RewindIfDifferentPreservePrediction leaves the current live
            // attribute alone when the server confirms its saved next-frame value.
            if (live.attributes.empty())
                continue;
            session.ApplyAttributeUpdate(live);
            pendingCorrection = true;
            if (boundary == history.size()) {
                // At the latest retained stamp, native comparison reads the live
                // evaluated component. Changed values belong to the next input frame.
                futureAttributeUpdates.push_back(std::move(update));
                continue;
            }

            history[boundary].attributeUpdates.push_back(update);
            auto movement = history[boundary].movementAttribute;
            auto attributes = history[boundary].attributes;
            auto presence = history[boundary].attributePresence;
            for (size_t i = boundary; i < history.size(); ++i) {
                Record& record = history[i];
                if (i == boundary) {
                    for (const auto& entry : update.attributes)
                        ApplyReplayAttribute(movement, attributes, presence, entry);
                } else {
                    for (const auto& later : record.attributeUpdates)
                        for (const auto& entry : later.attributes)
                            ApplyReplayAttribute(movement, attributes, presence, entry);
                }
                attributes.speed = GameSession::PredictedMovementSpeed(movement, record.input.sprint,
                                                                       record.freeze, record.effects);
                record.attributes.speed = attributes.speed;
                record.attributes.underwaterSpeed = attributes.underwaterSpeed;
                record.attributes.lavaSpeed = attributes.lavaSpeed;
                record.attributes.airDrag = attributes.airDrag;
                record.movementAttribute = movement;
                record.attributePresence = presence;
            }
            first = std::min(first, boundary);
        }
        ReplayFrom(session, first);
    }

    void LocalPlayer::ApplyEffectUpdates(GameSession& session) {
        const auto updates = session.TakeEffectUpdates();
        size_t first = history.size();
        size_t speedFrom = history.size();
        for (const auto& update : updates) {
            size_t boundary = history.size();
            for (size_t i = 0; i < history.size(); ++i) {
                if (physics::bds::ReplaysStatusEffectAt(update.tick, history[i].tick)) {
                    boundary = i;
                    break;
                }
            }
            if (boundary == history.size()) {
                // The live component already received this event. Retain its boundary for a
                // later correction that replays across the next recorded simulation tick.
                futureEffectUpdates.push_back(EffectUpdateAt(update, session.Movement().LastAuthTick() + 1));
                continue;
            }
            const auto event = EffectUpdateAt(update, history[boundary].tick);
            history[boundary].effectUpdates.push_back(event);
            auto effect = MergeEffectUpdate(FindEffect(history[boundary].effects, update.id), event);
            for (size_t i = boundary; i < history.size(); ++i) {
                Record& record = history[i];
                if (i != boundary) {
                    if (effect) {
                        effect->ticks = physics::bds::StatusEffectTicksAt(effect->ticks, history[i - 1].tick,
                                                                          record.tick);
                        if (effect->ticks == 0)
                            effect.reset();
                    }
                    for (const auto& later : record.effectUpdates)
                        if (later.id == update.id)
                            effect = MergeEffectUpdate(effect, later);
                }
                // Propagate the effective merge, not the original packet on every frame:
                // an ignored weaker update must stay ignored when the stronger effect expires.
                StoreEffect(record.effects, update.id, effect);
                if (ApplyEffectAttribute(record.attributes, update.id, effect))
                    first = std::min(first, i);
            }
            if (std::ranges::find(physics::bds::kEffectSpeedModifiers, update.id,
                                  &physics::bds::EffectSpeedModifier::effectId) !=
                physics::bds::kEffectSpeedModifiers.end())
                speedFrom = std::min(speedFrom, boundary);
        }
        if (speedFrom < history.size()) {
            auto movement = history[speedFrom].movementAttribute;
            for (size_t i = speedFrom; i < history.size(); ++i) {
                Record& record = history[i];
                if (i != speedFrom)
                    for (const auto& later : record.attributeUpdates)
                        for (const auto& entry : later.attributes)
                            if (MovementAttributeIndex(entry.name) == 0)
                                GameSession::ApplyMovementAttribute(movement, entry);
                const float speed = GameSession::PredictedMovementSpeed(movement, record.input.sprint,
                                                                        record.freeze, record.effects);
                if (speed != record.attributes.speed)
                    first = std::min(first, i);
                record.attributes.speed = speed;
                record.movementAttribute = movement;
            }
        }
        ReplayFrom(session, first);
    }

    void LocalPlayer::ApplyMovementEffectUpdates(GameSession& session) {
        size_t first = history.size();
        for (const auto& effect : session.TakeMovementEffects()) {
            const physics::bds::MovementEffect entry{effect.tick, effect.duration < -1 ? 0 : effect.duration,
                                                     static_cast<int32_t>(effect.type), true};
            bool inserted = false;
            if (!history.empty()) {
                const uint64_t boundary = std::max(effect.tick, history.front().tick);
                for (size_t i = 0; i < history.size(); ++i) {
                    if (history[i].tick <= boundary)
                        continue;
                    history[i].input.movementEffects.push_back(entry);
                    first = std::min(first, i);
                    inserted = true;
                    break;
                }
            }
            if (!inserted)
                futureMovementEffects.push_back(entry);
        }
        ReplayFrom(session, first);
    }

    void LocalPlayer::SyncFreeze(GameSession& session) {
        for (const auto& update : session.TakeFreezeUpdates()) {
            if (PERLIN_ENV("PERLIN_CORRECTION_LOG"))
                std::cout << "[freeze] value stamp=" << update.tick << " server=" << update.strength
                          << " newest=" << (history.empty() ? 0 : history.back().tick) << std::endl;
            if (update.tick == 0 || history.empty() || update.tick < history.front().tick ||
                update.tick > history.back().tick)
                continue;
            bool matched = update.tick == history.back().tick && freezeStrength == update.strength;
            for (const Record& r : history)
                if (r.tick == update.tick + 1)
                    matched = r.freeze == update.strength;
            if (matched)
                continue;
            float strength = update.strength;
            for (const Record& r : history)
                if (r.tick > update.tick)
                    strength = physics::bds::FreezeStep(strength, r.freezeRising);
            if (PERLIN_ENV("PERLIN_CORRECTION_LOG"))
                std::cout << "[freeze] resync stamp=" << update.tick << " server=" << update.strength
                          << " ours=" << freezeStrength << " now=" << strength << std::endl;
            freezeStrength = strength;
        }
    }

    void LocalPlayer::ApplyMotionUpdate(GameSession& session, const GameSession::MotionUpdate& update) {
        if (teleportMotionBoundary && update.tick <= *teleportMotionBoundary) {
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("move", "motion_before_teleport stamp={} boundary={}", update.tick,
                    *teleportMotionBoundary);
            return;
        }
        size_t first = history.size();
        bool inserted = false;
        if (!history.empty()) {
            const uint64_t boundary = std::max(update.tick, history.front().tick);
            for (size_t i = 0; i < history.size(); ++i) {
                if (history[i].tick <= boundary)
                    continue;
                history[i].motion = update.velocity;
                first = i;
                inserted = true;
                if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                    Log("move", "motion_replay stamp={} target={} records={}", update.tick, history[i].tick,
                        history.size() - i);
                break;
            }
        }
        if (!inserted)
            futureMotion.push_back(update);
        ReplayFrom(session, first);
    }

    void LocalPlayer::ReplayFrom(GameSession& session, size_t first) {
        if (first >= history.size())
            return;
        physics::State replay = history[first].before;
        LevelCollision world(session.NetLevel(), blocksPtr);
        for (size_t i = first; i < history.size(); ++i) {
            Record& record = history[i];
            record.before = replay;
            replay.yaw = record.yaw;
            ApplyTeleport(replay, record.teleport);
            ApplyMotion(replay, record.motion);
            if (record.simulated)
                physics::Step(replay, record.input, record.attributes, world);
            else
                replay.vx = replay.vy = replay.vz = 0;
            record.after = replay;
        }
        state = replay;
        previous = history.back().before;
        session.SetPose(static_cast<float>(state.x), static_cast<float>(state.y), static_cast<float>(state.z),
                        state.yaw, session.Movement().Pose().pitch);
    }

    void LocalPlayer::JavaAttackKnockback(GameSession& session) {
        physics::java189::ApplyAttackSlowdown(state, sprinting, javaSprintTicks);
        session.javaPlayer.SetSprintingAttribute(false);
    }

    void LocalPlayer::ApplyServerMotion(GameSession& session, Camera& camera,
                                        GameSession::ServerMotion motion) {
        if (session.IsJava() && motion.hasVelocity && !motion.teleport) {
            physics::java189::ApplyVelocity(
                state, {motion.javaVelocity[0], motion.javaVelocity[1], motion.javaVelocity[2]},
                motion.javaAddVelocity);
            return;
        }
        if (session.IsJava() && motion.hasRotation) {
            state.yaw = motion.yaw;
            camera.yaw = CameraYaw(motion.yaw);
            camera.pitch = -std::clamp(motion.pitch, -90.0f, 90.0f);
            javaYaw = motion.yaw;
            javaPitch = motion.pitch;
            javaCameraYaw = camera.yaw;
            javaCameraPitch = camera.pitch;
        }

        if (session.IsJava() && motion.teleport) {
            physics::java189::ApplyPositionCorrection(state, motion.pos[0], motion.pos[1], motion.pos[2],
                                                      motion.javaRelativeAxes);
            previous = state;
            history.clear();
            correctionOffset = {};
            ++teleportSerial;
            tickTravelDistance = 0;
            return;
        }
        if (motion.stampedVelocity) {
            ApplyMotionUpdate(session,
                              {motion.tick, {motion.velocity[0], motion.velocity[1], motion.velocity[2]}});
            return;
        }
        if (motion.teleport && !motion.filterTravel && !motion.correction) {
            const double jump = std::abs(motion.pos[0] - state.x) + std::abs(motion.pos[1] - state.y) +
                                std::abs(motion.pos[2] - state.z);
            if (jump > 16.0)
                placement = {true, motion.pos[0], motion.pos[1], motion.pos[2], tickCounter};
        }
        bool handled = false;
        if (motion.teleport && motion.filterTravel && motion.tick != 0 && !history.empty() &&
            motion.tick >= history.front().tick) {
            const float dx = static_cast<float>(motion.pos[0]) - static_cast<float>(state.x);
            const float dy = static_cast<float>(motion.pos[1]) - static_cast<float>(state.y);
            const float dz = static_cast<float>(motion.pos[2]) - static_cast<float>(state.z);
            if (std::sqrt(dx * dx + dy * dy + dz * dz) < 16.0f) {
                teleportMotionBoundary = motion.tick;
                std::erase_if(futureMotion, [&](const auto& v) {
                    return v.tick <= motion.tick;
                });
                size_t first = history.size();
                for (size_t i = 0; i < history.size(); ++i) {
                    if (history[i].tick <= motion.tick)
                        continue;
                    history[i].teleport = motion;
                    if (history[i].tick == motion.tick + 1)
                        history[i].motion.reset();
                    first = i;
                    break;
                }
                if (first == history.size())
                    futureTeleports.push_back(motion);
                else {
                    ++teleportSerial;
                    ReplayFrom(session, first);
                }
                if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                    Log("move", "teleport_replay stamp={} records={} queued={}", motion.tick,
                        history.size() - first, (first == history.size()));
                handled = true;
                motion.hasVelocity = false;
            }
        }
        if (motion.correction) {
            if (teleportMotionBoundary && motion.tick > *teleportMotionBoundary)
                state.hasTeleported = false;
            while (!history.empty() && history.front().tick < motion.tick)
                history.pop_front();
            if (PERLIN_ENV("PERLIN_CORRECTION_LOG") &&
                (history.empty() || history.front().tick != motion.tick))
                std::cout << "[correction] unmatched tick=" << motion.tick << " historyFront="
                          << (history.empty() ? -1 : static_cast<long long>(history.front().tick))
                          << " historySize=" << history.size() << " server=(" << motion.pos[0] << ","
                          << motion.pos[1] << "," << motion.pos[2] << ") ours=(" << state.x << "," << state.y
                          << "," << state.z << ")" << " hasTeleported=" << state.hasTeleported << std::endl;
            if (!history.empty() && history.front().tick == motion.tick) {
                Record& r = history.front();
                const double dx = r.after.x - motion.pos[0], dy = r.after.y - motion.pos[1],
                             dz = r.after.z - motion.pos[2];
                const double ex = r.after.vx - motion.velocity[0];
                const double ey = r.after.vy - motion.velocity[1];
                const double ez = r.after.vz - motion.velocity[2];
                const double posErr = dx * dx + dy * dy + dz * dz;
                const double velErr = ex * ex + ey * ey + ez * ez;

                const auto sq = [](double server, double ours) {
                    const float d = static_cast<float>(server) - static_cast<float>(ours);
                    return d * d;
                };
                const float posErrF = (sq(motion.pos[1], r.after.y) + sq(motion.pos[0], r.after.x)) +
                                      sq(motion.pos[2], r.after.z);
                const float velErrF =
                    (sq(motion.velocity[1], r.after.vy) + sq(motion.velocity[0], r.after.vx)) +
                    sq(motion.velocity[2], r.after.vz);

                if (PERLIN_ENV("PERLIN_CORRECTION_LOG")) {
                    std::ostringstream line;
                    line << std::setprecision(std::numeric_limits<float>::max_digits10)
                         << "[correction] tick=" << motion.tick << " dpos=(" << dx << "," << dy << "," << dz
                         << ") dvel=(" << ex << "," << ey << "," << ez << ") ours=(" << r.after.x << ","
                         << r.after.y << "," << r.after.z << ") server=(" << motion.pos[0] << ","
                         << motion.pos[1] << "," << motion.pos[2] << ") vel ours=(" << r.after.vx << ","
                         << r.after.vy << "," << r.after.vz << ") server=(" << motion.velocity[0] << ","
                         << motion.velocity[1] << "," << motion.velocity[2]
                         << ") ground ours=" << r.after.onGround << " server=" << motion.onGround
                         << " before=(" << r.before.x << "," << r.before.y << "," << r.before.z
                         << ") beforeVel=(" << r.before.vx << "," << r.before.vy << "," << r.before.vz
                         << ") fwd=" << r.input.forward << " strafe=" << r.input.strafe
                         << " jump=" << r.input.jump << " sprint=" << r.input.sprint
                         << " sneak=" << r.input.sneak << " yaw=" << r.yaw << " speed=" << r.attributes.speed;
                    std::cout << line.str() << std::endl;
                }
                if (posErrF > 1.0e-5f || velErrF > 1.0e-5f || r.after.onGround != motion.onGround) {
                    const physics::State shown = state;
                    const physics::State shownPrevious = previous;
                    if (PERLIN_ENV("PERLIN_BLOCK_DEBUG") || correctionReplays < 40 ||
                        correctionReplays % 100 == 0) {
                        const Level& lv = session.NetLevel();
                        auto name = [&](int bx, int by, int bz) {
                            return BlockPalette::Instance().Name(lv.GetBlock(bx, by, bz));
                        };
                        const int fx = static_cast<int>(std::floor(r.before.x)),
                                  fz = static_cast<int>(std::floor(r.before.z));
                        const int fy = static_cast<int>(std::floor(r.before.y - 0.001));
                        std::ostringstream diagnostic;
                        diagnostic << std::setprecision(std::numeric_limits<double>::max_digits10);
                        diagnostic << "[move] mismatch tick=" << motion.tick << " ours=(" << r.after.x << ","
                                   << r.after.y << "," << r.after.z << ") server=(" << motion.pos[0] << ","
                                   << motion.pos[1] << "," << motion.pos[2] << ") vel ours=(" << r.after.vx
                                   << "," << r.after.vy << "," << r.after.vz << ") server=("
                                   << motion.velocity[0] << "," << motion.velocity[1] << ","
                                   << motion.velocity[2] << ") ground ours=" << r.after.onGround
                                   << " server=" << motion.onGround << " fwd=" << r.input.forward
                                   << " strafe=" << r.input.strafe << " jump=" << r.input.jump
                                   << " sprint=" << r.input.sprint << " sneak=" << r.input.sneak
                                   << " feet=" << name(fx, fy + 1, fz) << " under=" << name(fx, fy, fz)
                                   << " east=" << name(fx + 1, fy + 1, fz)
                                   << " west=" << name(fx - 1, fy + 1, fz)
                                   << " north=" << name(fx, fy + 1, fz - 1)
                                   << " south=" << name(fx, fy + 1, fz + 1) << " before=(" << r.before.x
                                   << "," << r.before.y << "," << r.before.z << ") beforeVel=(" << r.before.vx
                                   << "," << r.before.vy << "," << r.before.vz << ") yaw=" << r.yaw
                                   << " speed=" << r.attributes.speed;
                        std::cout << diagnostic.str() << std::endl;
                    }
                    r.after.x = motion.pos[0];
                    r.after.y = motion.pos[1];
                    r.after.z = motion.pos[2];
                    r.after.vx = motion.velocity[0];
                    r.after.vy = motion.velocity[1];
                    r.after.vz = motion.velocity[2];
                    r.after.onGround = motion.onGround;
                    physics::State s = r.after;
                    LevelCollision world(session.NetLevel(), blocksPtr);
                    for (size_t i = 1; i < history.size(); i++) {
                        Record& q = history[i];
                        q.before = s;
                        s.yaw = q.yaw;
                        ApplyTeleport(s, q.teleport);
                        ApplyMotion(s, q.motion);
                        if (q.simulated)
                            physics::Step(s, q.input, q.attributes, world);
                        else
                            s.vx = s.vy = s.vz = 0;
                        q.after = s;
                    }
                    state = s;
                    previous = history.size() > 1 ? history.back().before : state;
                    correctionOffset.Correct({shown.x - state.x, shown.y - state.y, shown.z - state.z},
                                             {shownPrevious.x - previous.x, shownPrevious.y - previous.y,
                                              shownPrevious.z - previous.z},
                                             {state.vx, state.vy, state.vz});
                    session.SetPose(static_cast<float>(state.x), static_cast<float>(state.y),
                                    static_cast<float>(state.z), state.yaw, session.Movement().Pose().pitch);
                    correctionReplays++;
                    if (correctionReplays <= 5 || correctionReplays % 100 == 0)
                        Log("move", "replayed correction tick={} posErr={} velErr={} replayed={}",
                            motion.tick, std::sqrt(posErr), std::sqrt(velErr), (history.size() - 1));
                }
                history.pop_front();
                handled = true;
                motion.hasVelocity = false;
            }
        }
        if (motion.poseChanged && !handled) {
            if (!motion.teleport && !motion.correction) {
                state.hasBox = false;
                state.onGround = motion.onGround;
                state.horizontalCollision = state.horizontalCollisionX = state.horizontalCollisionZ = false;
                state.verticalCollision = state.collision = false;
            }
            state.x = motion.pos[0];
            state.y = motion.pos[1];
            state.z = motion.pos[2];
            previous = state;
            tickTravelDistance = 0.0;
            accumulator = 0.0;
            history.clear();
            correctionOffset = {};
            if (motion.teleport) {
                ++teleportSerial;
                teleportMotionBoundary = motion.tick ? motion.tick : session.Movement().LastAuthTick();
                futureMotion.clear();
                futureTeleports.clear();
                state.hasTeleported = motion.filterTravel;
                state.vx = state.vy = state.vz = 0;
                state.onGround = motion.onGround;
            }
            if (motion.correction)
                state.onGround = motion.onGround;
        }

        if (motion.hasVelocity) {
            state.vx = motion.velocity[0];
            state.vy = motion.velocity[1];
            state.vz = motion.velocity[2];
        }
        if (motion.hasRotation && !session.IsJava()) {
            camera.yaw = CameraYaw(motion.yaw);
            camera.pitch = std::clamp(BedrockPitch(motion.pitch), -89.0f, 89.0f);
        }
    }

}
