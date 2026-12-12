#include "world/movement/java/1.8.9/Physics.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "util/Angles.hpp"
#include "util/SimClock.hpp"

#include <optional>

#include "client/systems/model/EntityMotion.hpp"
namespace perlin::entity {
    namespace motion {
        float SignedPitch(float degrees) {
            if (!std::isfinite(degrees))
                return 0.0f;
            return std::clamp(math::WrapDegrees(degrees), -90.0f, 90.0f);
        }
    }
    namespace {
        void ItemServerUpdate(Entity& e, const glm::dvec3& target, bool onGround) {
            const auto now = SimClock::Now();
            if (e.haveServerPos) {
                const double dt = std::chrono::duration<double>(now - e.lastServerAt).count();
                if (dt > 0.001 && dt < 0.6)
                    e.vel = (target - e.lastServerPos) / std::max(1.0, dt * 20.0);
            }
            if (onGround)
                e.vel = glm::dvec3(0.0);
            e.lastServerPos = target;
            e.haveServerPos = true;
            e.lastServerAt = now;
            e.itemTarget = target;
            e.itemPending = true;
            e.onGround = onGround;
        }
    }

    namespace {
        bool IsProjectile(Entity& e) {
            if (e.projectile < 0)
                e.projectile = motion::Profile(e.type, e.javaEdition) ? 1 : 0;
            return e.projectile == 1;
        }

        void UpdateFlightAngles(Entity& e) {
            if (e.javaEdition || glm::dot(e.vel, e.vel) == 0)
                return;
            // Perlin uses negative yaw toward +X and negative pitch upward.
            const glm::vec3 v(e.vel);
            constexpr float toDegrees = 57.295776f;
            const glm::vec2 direction(std::atan2(-v.x, v.z) * toDegrees,
                                      -std::atan2(v.y, std::sqrt(v.x * v.x + v.z * v.z)) * toDegrees);
            // Bedrock also treats an all-zero previous rotation as uninitialised.
            if (!e.flightKnown || e.flightAngles == glm::vec2(0)) {
                e.prevFlightAngles = e.flightAngles = direction;
                e.flightKnown = true;
            } else {
                for (int i = 0; i < 2; ++i)
                    e.flightAngles[i] += math::WrapDegrees(direction[i] - e.flightAngles[i]) * 0.2f;
            }
        }

        constexpr float kTntGravity = 0.04f, kTntDrag = 0.98f;
        enum : int8_t { kNotBallistic = 0, kFallingBlock = 1, kPrimedTnt = 2 };
        int8_t BallisticKind(Entity& e) {
            if (e.ballistic < 0)
                e.ballistic = e.type == "minecraft:falling_block" ? kFallingBlock
                              : e.type == "minecraft:tnt"         ? kPrimedTnt
                                                                  : kNotBallistic;
            return e.ballistic;
        }

        double BallisticHalfWidth(const Entity& e) {
            return e.boxSent && e.boxWidth > 0 ? std::clamp(e.boxWidth * 0.5, 0.01, 2.0) : 0.49;
        }

        double BallisticHeight(const Entity& e) {
            return e.boxSent && e.boxHeight > 0 ? std::clamp(static_cast<double>(e.boxHeight), 0.01, 4.0)
                                                : 0.98;
        }

    }
    namespace motion {
        // A contact packet can arrive between two client ticks. Resolve its
        // penetration before the renderer can interpolate a sunken TNT frame.
        bool RepairTntContact(Entity& e, const EntityTracker::ItemCollider& hit, const Terrain& terrain) {
            if (!hit || BallisticKind(e) != kPrimedTnt)
                return true;
            const double half = BallisticHalfWidth(e), height = BallisticHeight(e);
            if (!e.javaEdition && !terrain.Ready(e.pos, e.pos, half))
                return false;
            const auto blocked = [&](const glm::dvec3& p) {
                return hit(p.x - half, p.y, p.z - half, p.x + half, p.y + height, p.z + half);
            };
            glm::dvec3 pos = e.pos;
            if (!motion::ResolveSupportOverlap(pos, blocked))
                return false;
            if (pos.y == e.pos.y)
                return true;
            e.pos = e.prevPos = pos;
            e.vel.y = std::max(0.0, e.vel.y);
            if (e.fallCorrection.y < 0.0)
                e.fallCorrection.y = 0.0;
            return true;
        }

    }
    namespace {
        // A server position for a falling block or primed TNT: the simulated path is pulled onto it
        // over a few ticks instead of jumping, and a large miss (a teleport, a missed motion packet) snaps.
        bool ReceiveBallistic(Entity& e, const glm::dvec3& next, bool onGround) {
            if (!e.ticked || BallisticKind(e) == kNotBallistic)
                return false;
            const glm::dvec3 miss = next - e.pos;
            if (e.fallHaveServer && e.fallTicksSince > 0 && !e.fallMotionFresh && !onGround &&
                e.fallTicksSince <= motion::kMaxPredictionTicks && glm::dot(miss, miss) > 1.0) {
                const auto displacement = next - e.fallLastServer;
                glm::dvec3 v;
                if (!e.javaEdition && e.ballistic == kPrimedTnt) {
                    // TNT moves after gravity, so the recovered next displacement
                    // already includes the gravity that the next tick will apply.
                    v = motion::EndVelocity(displacement, e.fallTicksSince, {kTntGravity, kTntDrag, kTntDrag},
                                            0);
                    v.y += kTntGravity;
                } else {
                    v = displacement / static_cast<double>(e.fallTicksSince);
                    v.y -= 0.04 * e.fallTicksSince * 0.5;
                }
                if (glm::dot(v, v) < 100.0)
                    e.vel = v;
            }
            e.fallHaveServer = true;
            e.fallLastServer = next;
            e.fallTicksSince = 0;
            e.fallMotionFresh = false;
            e.fallServerGrounded = onGround;
            if (onGround) {
                // A grounded sample is a contact point, not a falling target.
                // Never ease the vertical position through the supporting block.
                e.pos.y = e.prevPos.y = next.y;
                e.vel.y = 0.0;
            }
            // Mixing the new contact height with the old footprint can put
            // the actor inside a step. Reconcile all axes at a Bedrock landing.
            if (glm::dot(miss, miss) > 4.0 || (onGround && !e.javaEdition && e.ballistic == kPrimedTnt)) {
                e.pos = e.prevPos = next;
                e.fallCorrection = glm::dvec3(0.0);
            } else {
                e.fallCorrection = next - e.pos;
            }
            e.lerp.steps = 0;
            e.hasQueued = false;
            return true;
        }

        void PlaceNow(Entity& e, const Entity::Lerp& to) {
            e.pos = e.prevPos = to.pos;
            e.pitch = e.prevPitch = to.pitch;
            e.yaw = e.prevYaw = to.yaw;
            e.headYaw = e.prevHeadYaw = to.headYaw;
            e.lerp.steps = 0;
            e.hasQueued = false;
        }

        void LerpTo(Entity& e, const Entity::Lerp& to) {
            if (!to.forceCompletion && e.lerp.forceCompletion && e.lerp.steps != 0) {
                e.queued = to;
                e.hasQueued = true;
                return;
            }
            e.lerp = to;
        }

        void Receive(Entity& e, const glm::dvec3& next, float pitch, float yaw, float headYaw,
                     EntityTracker::MoveKind kind, uint64_t ticks, bool forceCompletion, bool onGround) {
            e.haveNet = true;
            e.netPos = next;
            e.netPitch = pitch;
            e.netYaw = yaw;
            e.netHeadYaw = headYaw;
            const Entity::Lerp to{next,
                                  pitch,
                                  yaw,
                                  headYaw,
                                  ticks >= 4 ? static_cast<int>(std::min<uint64_t>(ticks, 1000)) : 3,
                                  forceCompletion};
            const glm::dvec3 jump = next - e.pos;
            const bool farTeleport =
                kind == EntityTracker::MoveKind::Teleport && glm::dot(jump, jump) >= 0.25;
            if (kind != EntityTracker::MoveKind::Place && !farTeleport &&
                ReceiveBallistic(e, next, onGround)) {
                e.pitch = pitch;
                e.yaw = yaw;
                e.headYaw = headYaw;
                return;
            }
            if (IsProjectile(e) && e.ticked && kind != EntityTracker::MoveKind::Place && !farTeleport) {
                const auto profile = *motion::Profile(e.type, e.javaEdition);
                const glm::dvec3 delta = next - e.projLastServer;
                const double dist2 = glm::dot(delta, delta);
                if (e.projHaveServer && e.projTicksSince > 0 && !e.projMotionFresh && !onGround &&
                    dist2 > 1e-10 && e.projTicksSince <= motion::kMaxPredictionTicks) {
                    const auto velocity =
                        motion::EndVelocity(delta, e.projTicksSince, profile, e.projWaterTicks);
                    if (glm::dot(velocity, velocity) < 4096.0) {
                        e.vel = velocity;
                        if (e.arrowShakeTicks == 0)
                            e.arrowStopped = false;
                    }
                }
                const bool stoppedSample =
                    e.projHaveServer && e.projTicksSince > 0 && !e.projMotionFresh && dist2 <= 1e-10 &&
                    (e.type == "minecraft:arrow" || e.type == "minecraft:thrown_trident");
                if (stoppedSample && e.type == "minecraft:arrow")
                    e.arrowStopped = true;
                const bool wasBlocked = e.projBlocked;
                e.projMotionFresh = false;
                e.projHaveServer = true;
                e.projLastServer = next;
                e.projTicksSince = 0;
                e.projWaterTicks = 0;
                e.projBlocked = false;
                e.projGrounded = onGround || stoppedSample;
                if (e.projGrounded || e.arrowStopped)
                    e.vel = glm::dvec3(0.0);
                // Large corrections/impacts are authoritative; small discrepancies
                // are removed while the projectile continues flying, not by skipping a tick.
                if (e.projGrounded || e.arrowStopped || wasBlocked || glm::dot(jump, jump) > 4.0) {
                    e.pos = next;
                    if (glm::dot(jump, jump) > 144.0)
                        e.prevPos = next;
                    e.projCorrection = glm::dvec3(0.0);
                } else {
                    e.projCorrection = jump;
                }
                e.pitch = pitch;
                e.yaw = yaw;
                e.headYaw = headYaw;
                e.lerp.steps = 0;
                e.hasQueued = false;
                return;
            }

            if (kind == EntityTracker::MoveKind::Place || farTeleport || !e.ticked) {
                e.projCorrection = glm::dvec3(0.0);
                e.projHaveServer = IsProjectile(e);
                e.projLastServer = next;
                e.projTicksSince = 0;
                e.projWaterTicks = 0;
                e.projBlocked = false;
                e.projGrounded = onGround;
                if (IsProjectile(e) && (kind == EntityTracker::MoveKind::Place || farTeleport)) {
                    e.flightKnown = false;
                    e.arrowStopped = onGround;
                    e.arrowShakeTicks = 0;
                    if (onGround)
                        e.vel = glm::dvec3(0.0);
                }
                e.projMotionFresh = false;
                e.fallHaveServer = BallisticKind(e) != kNotBallistic;
                e.fallLastServer = next;
                e.fallTicksSince = 0;
                e.fallServerGrounded = onGround && e.fallHaveServer;
                e.fallMotionFresh = false;
                if (e.fallServerGrounded)
                    e.vel.y = 0.0;
                e.fallCorrection = glm::dvec3(0.0);
                PlaceNow(e, to);
            } else
                LerpTo(e, to);
        }
    }

    void EntityTracker::Move(uint64_t rid, glm::dvec3 pos, float pitch, float yaw, float headYaw,
                             bool onGround, MoveKind kind, uint64_t ticks, bool forceCompletion) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        Entity& e = it->second;
        if (e.isItem && e.simulated) {
            ItemServerUpdate(e, pos, onGround);
            return;
        }
        const glm::dvec3 next = e.isPlayer ? glm::dvec3(pos.x, pos.y - kPlayerEye, pos.z) : pos;
        if (e.dying && e.isPlayer && glm::dot(next - e.pos, next - e.pos) > 2.25)
            e.dying = false;
        Receive(e, next, motion::SignedPitch(pitch), yaw, headYaw, kind, ticks, forceCompletion, onGround);
        e.onGround = onGround;
        motion::RepairTntContact(e, itemCollider, terrain);
        e.moveSerial++;
    }

    void EntityTracker::MoveJava(uint64_t rid, glm::dvec3 position, bool relative, bool hasPosition,
                                 std::optional<float> yaw, std::optional<float> pitch, bool onGround) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        auto& e = it->second;
        const auto base = e.haveNet ? e.netPos : e.pos;
        const auto next = hasPosition ? (relative ? base + position : position) : base;
        const float nextYaw = yaw.value_or(e.haveNet ? e.netYaw : e.yaw);
        const float nextPitch = motion::SignedPitch(pitch.value_or(e.haveNet ? e.netPitch : e.pitch));
        const float head = e.haveNet ? e.netHeadYaw : e.headYaw;
        if (e.isItem && e.simulated) {
            e.haveNet = true;
            e.netPos = next;
            ItemServerUpdate(e, next, onGround);
            return;
        }
        // A rotation-only packet is not a position correction for a moving projectile.
        if (!hasPosition && (IsProjectile(e) || BallisticKind(e) != kNotBallistic)) {
            e.yaw = e.netYaw = nextYaw;
            e.pitch = e.netPitch = nextPitch;
            e.onGround = onGround;
            if (onGround && IsProjectile(e)) {
                e.projGrounded = true;
                e.projCorrection = glm::dvec3(0.0);
                e.vel = glm::dvec3(0.0);
            }
            return;
        }
        Receive(e, next, nextPitch, nextYaw, head, MoveKind::Lerp, 3, false, onGround);
        e.onGround = onGround;
        ++e.moveSerial;
    }

    void EntityTracker::CorrectJavaVehicle(uint64_t rid, glm::dvec3 pos, float yaw, float pitch) {
        std::lock_guard lock(mutex);
        auto it = entities.find(rid);
        if (it == entities.end())
            return;
        auto& e = it->second;
        e.pos = e.prevPos = e.netPos = pos;
        e.yaw = e.prevYaw = e.netYaw = yaw;
        e.pitch = e.prevPitch = e.netPitch = pitch;
        e.haveNet = true;
        e.lerp = {};
        e.hasQueued = false;
        ++e.javaVehicleCorrectionSerial;
        ++e.moveSerial;
    }
    void EntityTracker::SetJavaKnockbackResistance(uint64_t rid, double value) {
        std::lock_guard lock(mutex);
        auto it = entities.find(rid);
        if (it != entities.end() && it->second.javaEdition && std::isfinite(value))
            it->second.javaKnockbackResistance = std::clamp(value, 0.0, 1.0);
    }

    bool EntityTracker::PredictJavaImpulse(const Entity& target, glm::dvec3 velocity) {
        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z))
            return false;

        std::lock_guard lock(mutex);
        auto it = entities.find(target.runtimeId);
        if (it == entities.end())
            return false;

        auto& current = it->second;
        if (!current.javaEdition || current.spawnSerial != target.spawnSerial ||
            current.moveSerial != target.moveSerial || current.javaMotionSerial != target.javaMotionSerial ||
            current.vel != target.vel || current.javaKnockbackResistance != target.javaKnockbackResistance)
            return false;

        current.vel = velocity;
        ++current.javaMotionSerial;
        return true;
    }

    bool EntityTracker::PredictJavaVehicle(const Entity& mount, glm::dvec3 pos, glm::dvec3 velocity,
                                           float yaw, float pitch, bool ground,
                                           std::optional<std::array<bool, 2>> paddles) {
        std::lock_guard lock(mutex);
        auto it = entities.find(mount.runtimeId);
        if (it == entities.end() || it->second.spawnSerial != mount.spawnSerial ||
            it->second.javaVehicleCorrectionSerial != mount.javaVehicleCorrectionSerial)
            return false;

        auto& e = it->second;
        if (paddles) {
            e.props["java_left_paddle"] = (*paddles)[0] ? 1.f : 0.f;
            e.props["java_right_paddle"] = (*paddles)[1] ? 1.f : 0.f;
        }

        e.pos = pos;
        e.vel = velocity;
        e.yaw = yaw;
        e.pitch = pitch;
        e.onGround = ground;
        e.lerp = {};
        e.hasQueued = false;
        return true;
    }
    void EntityTracker::RotateJavaHead(uint64_t rid, float head) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        auto& e = it->second;
        e.headYaw = e.netHeadYaw = head;
        if (e.lerp.steps)
            e.lerp.headYaw = head;
        if (e.hasQueued)
            e.queued.headYaw = head;
    }

    void EntityTracker::SetJavaPlayerInfo(const std::string& uuid, const std::string& name, int mode) {
        std::lock_guard lock(mutex);
        for (auto& [rid, e] : entities)
            if (e.isPlayer && e.uuid == uuid) {
                e.javaEdition = true;
                if (!name.empty())
                    e.name = name;
                if (mode >= 0)
                    e.spectator = mode == 3;
            }
    }

    void EntityTracker::SetJavaSkinParts(uint64_t rid, uint8_t parts) {
        std::lock_guard lock(mutex);
        if (auto it = entities.find(rid); it != entities.end())
            it->second.javaSkinParts = parts & 0x7f;
    }

    void EntityTracker::MoveDelta(uint64_t rid, const double* x, const double* y, const double* z,
                                  const float* pitch, const float* yaw, const float* headYaw, bool onGround,
                                  bool teleport, uint64_t ticks, bool forceCompletion) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        Entity& e = it->second;
        if (e.isItem && e.simulated) {
            ItemServerUpdate(e, glm::dvec3(x ? *x : e.pos.x, y ? *y : e.pos.y, z ? *z : e.pos.z), onGround);
            return;
        }
        if (!e.haveNet) {
            e.netPos = e.pos;
            e.netPitch = e.pitch;
            e.netYaw = e.yaw;
            e.netHeadYaw = e.headYaw;
        }
        // Rotation-only deltas must not reset prediction or pull a projectile
        // back to its previous positional sample.
        if (!x && !y && !z && (IsProjectile(e) || BallisticKind(e) != kNotBallistic)) {
            if (pitch)
                e.pitch = e.netPitch = motion::SignedPitch(*pitch);
            if (yaw)
                e.yaw = e.netYaw = *yaw;
            if (headYaw)
                e.headYaw = e.netHeadYaw = *headYaw;
            if (onGround && IsProjectile(e)) {
                e.projGrounded = true;
                e.projCorrection = glm::dvec3(0.0);
                e.vel = glm::dvec3(0.0);
            }
            if (BallisticKind(e) != kNotBallistic) {
                e.fallServerGrounded = onGround;
                if (onGround) {
                    if (BallisticKind(e) != kPrimedTnt)
                        e.pos.y = e.prevPos.y = e.netPos.y;
                    e.vel.y = e.fallCorrection.y = 0.0;
                }
            }
            e.onGround = onGround;
            motion::RepairTntContact(e, itemCollider, terrain);
            return;
        }
        const bool keepContactY = !y && onGround && BallisticKind(e) == kPrimedTnt;
        const double lastWireY = e.netPos.y;
        const glm::dvec3 next(x ? *x : e.netPos.x,
                              y ? (e.isPlayer ? *y - kPlayerEye : *y) : (keepContactY ? e.pos.y : lastWireY),
                              z ? *z : e.netPos.z);
        Receive(e, next, pitch ? motion::SignedPitch(*pitch) : e.netPitch, yaw ? *yaw : e.netYaw,
                headYaw ? *headYaw : e.netHeadYaw, teleport ? MoveKind::Teleport : MoveKind::Lerp, ticks,
                forceCompletion, onGround);
        if (keepContactY)
            e.netPos.y = lastWireY;
        e.onGround = onGround;
        motion::RepairTntContact(e, itemCollider, terrain);
        e.moveSerial++;
    }

    void EntityTracker::RotateHead(uint64_t rid, float pitch, float headYaw, bool onGround) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        Entity& e = it->second;
        e.prevPitch = e.pitch;
        e.prevHeadYaw = e.headYaw;
        e.pitch = e.netPitch = e.lerp.pitch = e.queued.pitch = motion::SignedPitch(pitch);
        e.headYaw = e.netHeadYaw = e.lerp.headYaw = e.queued.headYaw = headYaw;
        e.onGround = onGround;
        e.moveSerial++;
    }

    void EntityTracker::TickInterpolation() {
        std::lock_guard lock(mutex);
        for (auto& [rid, e] : entities) {
            e.prevPos = e.pos;
            e.prevPitch = e.pitch;
            e.prevYaw = e.yaw;
            e.prevHeadYaw = e.headYaw;
            e.ticked = true;
            e.prevFlightAngles = e.flightAngles;
            if (e.javaEdition && (e.type == "minecraft:boat" || e.type == "minecraft:chest_boat")) {
                for (int side = 0; side < 2; ++side) {
                    const auto key = side == 0 ? "java_left_paddle" : "java_right_paddle";
                    const auto active = e.props.find(key);
                    if (active != e.props.end() && active->second != 0)
                        e.javaRowing[side] += 0.3926991f;
                    else
                        e.javaRowing[side] = 0;
                }
            }

            if (e.fuseTicks > 0)
                --e.fuseTicks;
            if (e.arrowShakeTicks > 0)
                --e.arrowShakeTicks;
            if (e.isItem && e.simulated && !pickups.contains(rid)) {
                StepItemLocked(e);
                continue;
            }
            if (e.squishy < 0)
                e.squishy = e.type == "minecraft:slime" || e.type == "minecraft:magma_cube" ? 1 : 0;
            if (e.squishy == 1) {
                e.prevSquish = e.squish;
                e.squish += (e.targetSquish - e.squish) * 0.5f;
                if (e.onGround && !e.squishWasOnGround)
                    e.targetSquish = -0.5f;
                else if (!e.onGround && e.squishWasOnGround)
                    e.targetSquish = 1.0f;
                e.squishWasOnGround = e.onGround;
                e.targetSquish *= 0.6f;
            }
            if (e.isSelf || e.localOnly || pickups.contains(rid))
                continue;
            if (IsProjectile(e) && (e.projHaveServer || glm::dot(e.vel, e.vel) > 1e-8)) {
                StepProjectileLocked(e);
                continue;
            }
            if (BallisticKind(e) != kNotBallistic) {
                StepBallisticLocked(e);
                continue;
            }

            if (e.hasQueued) {
                if (e.lerp.forceCompletion && e.lerp.steps != 0) {
                    e.queued.steps = std::max(e.queued.steps, 2) - 1;
                } else {
                    e.lerp = e.queued;
                    e.lerp.forceCompletion = false;
                    e.hasQueued = false;
                }
            }

            if (e.lerp.steps > 0) {
                if (e.lerp.steps == 1) {
                    e.pos = e.lerp.pos;
                    e.pitch = e.lerp.pitch;
                    e.yaw = e.lerp.yaw;
                    e.headYaw = e.lerp.headYaw;
                } else {
                    const double f = 1.0 / e.lerp.steps;
                    e.pos += (e.lerp.pos - e.pos) * f;
                    e.pitch += math::WrapDegrees(e.lerp.pitch - e.pitch) * static_cast<float>(f);
                    e.yaw += math::WrapDegrees(e.lerp.yaw - e.yaw) * static_cast<float>(f);
                    e.headYaw += math::WrapDegrees(e.lerp.headYaw - e.headYaw) * static_cast<float>(f);
                }
                e.lerp.steps--;
            }
        }
    }

}
namespace perlin::entity {
    void EntityTracker::SetMotion(uint64_t rid, glm::dvec3 velocity, std::optional<bool> onGround) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;

        auto& e = it->second;
        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z) ||
            glm::dot(velocity, velocity) > 4096.0)
            return;
        e.vel = velocity;
        if (e.javaEdition)
            ++e.javaMotionSerial;

        if (BallisticKind(e) != kNotBallistic) {
            e.fallMotionFresh = true;
            if (onGround)
                e.fallServerGrounded = *onGround;
            else if (velocity.y > 1e-6)
                e.fallServerGrounded = false;
            if (e.fallServerGrounded)
                e.vel.y = 0.0;
        }
        if (onGround) {
            e.onGround = *onGround;
            if (*onGround && BallisticKind(e) != kNotBallistic && e.vel.y < 0.0)
                e.vel.y = 0.0;
        }
        if (IsProjectile(e)) {
            const bool moving = glm::dot(velocity, velocity) >= 1e-8;
            // A zero spawn vector is not evidence against a subsequent position-only launch.
            e.projMotionFresh = e.javaEdition || moving || e.projHaveServer;
            e.projMotionAge = 0;
            if (!e.projHaveServer) {
                e.projHaveServer = true;
                e.projLastServer = e.pos;
                e.projTicksSince = 0;
            }
            e.projGrounded = !moving || onGround.value_or(false);
            if (e.projGrounded) {
                e.projCorrection = glm::dvec3(0);
                e.vel = glm::dvec3(0);
            } else {
                e.projBlocked = false;
                if (!e.flightKnown)
                    UpdateFlightAngles(e);
            }
            if (e.type == "minecraft:arrow") {
                e.arrowStopped = !moving || e.projGrounded;
                if (!e.arrowStopped)
                    e.arrowShakeTicks = 0;
            }
        }
        if (it->second.isItem)
            it->second.simulated = true;
    }

    void EntityTracker::SetFuseLength(uint64_t rid, int ticks) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it != entities.end() && it->second.type == "minecraft:tnt")
            it->second.fuseTicks = std::clamp(ticks, 0, 72000);
    }

    void EntityTracker::ArrowShake(uint64_t rid) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end() || it->second.type != "minecraft:arrow")
            return;
        auto& e = it->second;
        e.arrowShakeTicks = 7;
        e.arrowStopped = true;
        e.vel = glm::dvec3(0.0);
        e.projMotionFresh = false;
        e.projCorrection = glm::dvec3(0.0);
    }

    void EntityTracker::SetItemCollider(ItemCollider hit) {
        std::lock_guard lock(mutex);
        itemCollider = std::move(hit);
    }

    void EntityTracker::SetPredictionTerrain(motion::Terrain world) {
        std::lock_guard lock(mutex);
        terrain = std::move(world);
    }

    void EntityTracker::StepProjectileLocked(Entity& e) {
        e.projTicksSince = std::min(e.projTicksSince + 1, 1000000);
        e.projMotionAge = std::min(e.projMotionAge + 1, 1000000);
        const bool stopped = e.arrowStopped || e.projGrounded || e.projBlocked ||
                             std::min(e.projTicksSince, e.projMotionAge) > motion::kMaxPredictionTicks ||
                             (e.javaEdition && glm::dot(e.vel, e.vel) < 1e-10);
        const auto correction = e.projCorrection * 0.5;
        if (stopped && glm::dot(correction, correction) <= 1e-10)
            return;
        const auto p = *motion::Profile(e.type, e.javaEdition);
        const double half = e.boxSent && e.boxWidth > 0 ? std::min(e.boxWidth * 0.5, 2.0) : p.width * 0.5;
        const auto corrected = e.pos + correction;
        const glm::dvec3 next =
            e.javaEdition ? corrected + e.vel : glm::dvec3(glm::vec3(corrected) + glm::vec3(e.vel));
        if (!e.javaEdition &&
            (!terrain.Ready(e.pos, corrected, half) || (!stopped && !terrain.Ready(corrected, next, half)))) {
            // Hold at the last safe position until the terrain or a new sample arrives.
            if (e.projTicksSince == 1)
                e.pos = e.prevPos = e.projLastServer;
            e.projCorrection = glm::dvec3(0);
            return;
        }
        const auto blocked = [&](const glm::dvec3& at) {
            constexpr double r = 0.001;
            return itemCollider && itemCollider(at.x - r, at.y - r, at.z - r, at.x + r, at.y + r, at.z + r);
        };
        const auto sweep = [&](const glm::dvec3& from, const glm::dvec3& delta) -> std::optional<double> {
            if (!e.javaEdition && terrain.query)
                return terrain.Trace(from, delta);
            if (!itemCollider)
                return std::nullopt;
            constexpr double r = 0.001;
            const auto to = from + delta;
            if (!itemCollider(std::min(from.x, to.x) - r, std::min(from.y, to.y) - r,
                              std::min(from.z, to.z) - r, std::max(from.x, to.x) + r,
                              std::max(from.y, to.y) + r, std::max(from.z, to.z) + r))
                return std::nullopt;
            const double fraction = motion::SweepFraction(from, delta, blocked);
            if (fraction < 1)
                return fraction;
            return std::nullopt;
        };
        if (glm::dot(correction, correction) > 1e-10) {
            if (const auto contact = sweep(e.pos, correction)) {
                e.pos += correction * *contact;
                e.projCorrection = glm::dvec3(0);
                e.projBlocked = true;
                return;
            }
            e.pos += correction;
            e.projCorrection -= correction;
        } else
            e.projCorrection = glm::dvec3(0.0);
        if (stopped)
            return;
        const double height = e.boxSent && e.boxHeight > 0 ? std::min(e.boxHeight, 4.f) : p.height;
        bool water = false;
        if (terrain.query && p.airDrag != p.liquidDrag) {
            if (e.javaEdition) {
                const auto cell = glm::ivec3(glm::floor(e.pos));
                water = terrain.query(cell.x, cell.y, cell.z).fluid != 0;
            } else {
                water = terrain.InWater(e.pos, half, height);
            }
        }
        if (water && e.projTicksSince <= motion::kMaxPredictionTicks)
            e.projWaterTicks |= 1u << (e.projTicksSince - 1);
        if (const auto contact = sweep(e.pos, next - e.pos)) {
            e.pos += (next - e.pos) * *contact;
            e.projBlocked = true; // visual only; the server decides impact, bounce and removal
            e.projCorrection = glm::dvec3(0);
            return;
        }
        UpdateFlightAngles(e);
        e.pos = next;
        e.vel = motion::AdvanceVelocity(e.vel, p, water, e.javaEdition);
    }

    // Predict the Bedrock actor between position packets, retaining the server's
    // feet origin and sweeping each axis against real collision shapes.
    void EntityTracker::StepBallisticLocked(Entity& e) {
        e.fallTicksSince = std::min(e.fallTicksSince + 1, 1000000);
        const bool tnt = e.ballistic == kPrimedTnt;
        const double half = BallisticHalfWidth(e), height = BallisticHeight(e);
        const auto corrected = e.pos + e.fallCorrection * 0.5;
        if (!itemCollider || (!e.javaEdition && (!terrain.Ready(e.pos, corrected, half) ||
                                                 !terrain.Ready(corrected, corrected + e.vel, half)))) {
            // Missing support is indistinguishable from air while a column streams.
            if (e.fallHaveServer && (!itemCollider || e.fallTicksSince == 1))
                e.pos = e.prevPos = e.fallLastServer;
            e.fallCorrection = glm::dvec3(0.0);
            return;
        }
        const auto blocked = [&](const glm::dvec3& p) {
            return itemCollider &&
                   itemCollider(p.x - half, p.y, p.z - half, p.x + half, p.y + height, p.z + half);
        };
        const auto sweep = [&](const glm::dvec3& from, const glm::dvec3& delta) {
            if (!itemCollider)
                return 1.0;
            const auto to = from + delta;
            if (!itemCollider(std::min(from.x, to.x) - half, std::min(from.y, to.y),
                              std::min(from.z, to.z) - half, std::max(from.x, to.x) + half,
                              std::max(from.y, to.y) + height, std::max(from.z, to.z) + half))
                return 1.0;
            return motion::SweepFraction(from, delta, blocked);
        };
        // Repair shallow support overlap before stepping; if the world is not
        // loaded or the actor is fully obstructed, wait for the next sample.
        if (tnt && (!e.javaEdition || e.vel.y <= 0.0) && !motion::RepairTntContact(e, itemCollider, terrain))
            return;
        glm::dvec3 p = e.pos;
        const glm::dvec3 pull = e.fallCorrection * 0.5;
        if (glm::dot(pull, pull) > 1e-10) {
            // Reconcile axis by axis so a blocked vertical correction does not
            // prevent the horizontal position from catching up.
            for (int axis : {1, 0, 2}) {
                glm::dvec3 delta(0.0);
                delta[axis] = pull[axis];
                if (std::abs(delta[axis]) < 1e-12)
                    continue;
                const double f = sweep(p, delta);
                p += delta * f;
                if (f < 1.0)
                    e.fallCorrection[axis] = 0.0;
                else
                    e.fallCorrection[axis] -= delta[axis];
            }
        } else
            e.fallCorrection = glm::dvec3(0.0);
        if (e.fallServerGrounded)
            e.vel.y = 0.0;
        else if (tnt)
            e.vel.y = e.javaEdition ? e.vel.y - 0.04 : static_cast<float>(e.vel.y) - kTntGravity;
        else
            e.vel.y = (e.vel.y - 0.04) * 0.98;
        bool grounded = e.fallServerGrounded;
        const auto moveAxis = [&](int axis) {
            if (std::abs(e.vel[axis]) < 1e-12)
                return;
            glm::dvec3 delta(0.0);
            delta[axis] = e.vel[axis];
            const double f = sweep(p, delta);
            p += delta * f;
            if (f < 1.0) {
                if (axis == 1 && e.vel.y < 0) {
                    grounded = true;
                    if (e.fallCorrection.y < 0.0)
                        e.fallCorrection.y = 0.0;
                }
                e.vel[axis] = 0.0;
            }
        };
        moveAxis(1);
        moveAxis(0);
        moveAxis(2);
        if (tnt && !e.javaEdition) {
            glm::vec3 velocity = glm::vec3(e.vel) * kTntDrag;
            if (grounded)
                velocity *= glm::vec3(0.7f, -0.5f, 0.7f);
            e.vel = velocity;
        } else if (tnt) {
            e.vel *= 0.98;
            if (grounded) {
                e.vel.x *= 0.7;
                e.vel.z *= 0.7;
            }
        }
        if (glm::dot(p - e.pos, p - e.pos) > 1e-12) {
            e.pos = p;
            e.moveSerial++;
        }
        e.onGround = grounded;
    }

    void EntityTracker::StepItemLocked(Entity& e) {
        if (e.itemPending) {
            e.itemPending = false;
            e.pos = e.itemTarget;
            e.moveSerial++;
            return;
        }
        if (!itemCollider)
            return;
        constexpr double kHalf = 0.125, kHeight = 0.25;
        const auto blocked = [&](double x, double y, double z) {
            return itemCollider(x - kHalf, y, z - kHalf, x + kHalf, y + kHeight, z + kHalf);
        };
        {
            if (e.haveServerPos && SimClock::Now() - e.lastServerAt < std::chrono::milliseconds(70))
                return;
            e.vel.y -= 0.04;
            glm::dvec3 p = e.pos;
            bool grounded = false;
            const double ny = p.y + e.vel.y;
            if (blocked(p.x, ny, p.z)) {
                if (e.vel.y < 0.0) {
                    grounded = true;

                    double lo = ny, hi = p.y;
                    if (!blocked(p.x, hi, p.z)) {
                        for (int i = 0; i < 10; i++) {
                            const double mid = (lo + hi) * 0.5;
                            (blocked(p.x, mid, p.z) ? lo : hi) = mid;
                        }
                        p.y = hi;
                    }
                }
                e.vel.y = 0.0;
            } else {
                p.y = ny;
            }
            const double nx = p.x + e.vel.x;
            if (blocked(nx, p.y, p.z))
                e.vel.x = 0.0;
            else
                p.x = nx;
            const double nz = p.z + e.vel.z;
            if (blocked(p.x, p.y, nz))
                e.vel.z = 0.0;
            else
                p.z = nz;
            const double friction = grounded ? 0.98 * 0.6 : 0.98;
            e.vel.x *= friction;
            e.vel.z *= friction;
            e.vel.y *= 0.98;
            if (grounded && std::fabs(e.vel.x) < 1e-3 && std::fabs(e.vel.z) < 1e-3)
                e.vel.x = e.vel.z = 0.0;
            if (glm::dot(p - e.pos, p - e.pos) > 1e-10) {
                e.pos = p;
                e.moveSerial++;
            }
            e.onGround = grounded;
        }
    }
}
