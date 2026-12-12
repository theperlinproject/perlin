#include "world/movement/Java189Physics.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "util/Angles.hpp"
#include "util/SimClock.hpp"

#include <optional>

namespace perlin::entity {
    namespace {
        float SignedPitch(float degrees) {
            if (!std::isfinite(degrees))
                return 0.0f;
            return std::clamp(math::WrapDegrees(degrees), -90.0f, 90.0f);
        }
        double NowMs() {
            return std::chrono::duration<double, std::milli>(SimClock::Now().time_since_epoch()).count();
        }
        constexpr double kPickupMs = 160.0;
        constexpr double kDeathMs = 1100.0;
        bool RepairTntContact(Entity& e, const EntityTracker::ItemCollider& hit);
    }

    void EntityTracker::Clear() {
        std::lock_guard lock(mutex);
        entities.clear();
        byUnique.clear();
        deaths.clear();
        corpses.clear();
        localServerAnimations.clear();
        pickups.clear();
    }

    void EntityTracker::PlayServerAnimation(std::span<const uint64_t> targets, uint64_t localRuntimeId,
                                            const std::shared_ptr<const ServerAnimation>& animation) {
        constexpr size_t maxStates = 32;
        const auto play = [&](ServerAnimations& states) {
            std::erase_if(states, [&](const auto& state) {
                return state->controller == animation->controller && state->animation == animation->animation;
            });
            if (states.size() == maxStates)
                states.erase(states.begin());
            states.push_back(animation);
        };

        std::lock_guard lock(mutex);
        for (const uint64_t id : targets) {
            if (id != 0 && id == localRuntimeId)
                play(localServerAnimations);
            else if (const auto actor = entities.find(id); actor != entities.end())
                play(actor->second.serverAnimations);
        }
    }

    ServerAnimations EntityTracker::LocalServerAnimations() const {
        std::lock_guard lock(mutex);
        return localServerAnimations;
    }

    void EntityTracker::ClearServerAnimations() {
        std::lock_guard lock(mutex);
        localServerAnimations.clear();
        for (auto& [id, actor] : entities)
            actor.serverAnimations.clear();
    }

    void EntityTracker::AttachSkinLocked(Entity& e) {
        if (!e.isPlayer)
            return;
        const auto it = skins.find(e.uuid);
        if (it != skins.end())
            e.skin = it->second;
    }

    void EntityTracker::UnindexLocked(const Entity& e) const {
        const auto it = byUnique.find(e.uniqueId);
        if (it != byUnique.end() && it->second == e.runtimeId)
            byUnique.erase(it);
    }

    void EntityTracker::EraseActorLocked(uint64_t rid) {
        if (const auto it = entities.find(rid); it != entities.end()) {
            UnindexLocked(it->second);
            entities.erase(it);
        }
        deaths.erase(rid);
        corpses.erase(rid);
        pickups.erase(rid);
    }

    Entity& EntityTracker::PrepareSpawnLocked(uint64_t rid, int64_t uid, const std::string& type,
                                              const std::string& uuid) {
        if (const auto previous = byUnique.find(uid); previous != byUnique.end() && previous->second != rid)
            EraseActorLocked(previous->second);
        // A retained corpse has already been unindexed by Remove(). A new spawn
        // supersedes it, even when the server assigns a different runtime ID.
        for (auto it = corpses.begin(); it != corpses.end();) {
            const auto actor = entities.find(*it);
            if (actor != entities.end() && actor->second.uniqueId == uid) {
                const uint64_t old = *it++;
                EraseActorLocked(old);
            } else
                ++it;
        }
        if (const auto existing = entities.find(rid);
            existing != entities.end() && existing->second.uniqueId == uid && existing->second.type == type &&
            existing->second.uuid == uuid && !existing->second.dying && !existing->second.localOnly)
            return existing->second;
        EraseActorLocked(rid);
        Entity& e = entities[rid];
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.spawnSerial = NextSpawnSerial();
        return e;
    }

    void EntityTracker::AddPlayer(uint64_t rid, int64_t uid, const std::string& uuid, const std::string& name,
                                  glm::dvec3 feetPos, float pitch, float yaw, float headYaw, uint64_t flags,
                                  const std::string& mainHand, bool javaEdition) {
        std::lock_guard lock(mutex);
        Entity& e = PrepareSpawnLocked(rid, uid, "minecraft:player", uuid);
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = "minecraft:player";
        e.isPlayer = true;
        e.javaEdition = javaEdition;
        e.uuid = uuid;
        e.name = name;
        e.pos = feetPos;
        e.pitch = SignedPitch(pitch);
        e.yaw = yaw;
        e.headYaw = headYaw;
        e.prevPos = e.pos;
        e.prevPitch = e.pitch;
        e.prevYaw = e.yaw;
        e.prevHeadYaw = e.headYaw;
        e.lerp.steps = 0;
        e.hasQueued = false;
        e.haveNet = false;
        if (!e.flagsKnown || flags != 0)
            e.flags = flags;
        e.mainHand = mainHand;
        e.mainHandAux = 0;
        e.isSelf = rid == selfRuntime && rid != 0;
        ReviveLocked(e);
        ++e.moveSerial;
        byUnique[uid] = rid;
        AttachSkinLocked(e);
    }

    void EntityTracker::AddEntity(uint64_t rid, int64_t uid, const std::string& type, glm::dvec3 feetPos,
                                  float pitch, float yaw, float headYaw, uint64_t flags, float scale,
                                  int variant, int markVariant, int color, bool javaEdition) {
        std::lock_guard lock(mutex);
        Entity& e = PrepareSpawnLocked(rid, uid, type);
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = type;
        e.javaEdition = javaEdition;
        if (type == "minecraft:tnt" && e.fuseTicks < 0)
            e.fuseTicks = 80;
        if (type == "minecraft:tnt" || type == "minecraft:falling_block") {
            e.fallHaveServer = true;
            e.fallLastServer = feetPos;
            e.fallTicksSince = 0;
            e.fallCorrection = glm::dvec3(0.0);
            e.fallServerGrounded = e.fallMotionFresh = false;
            e.onGround = false;
        }
        e.isPlayer = type == "minecraft:player";
        e.pos = feetPos;
        e.pitch = SignedPitch(pitch);
        e.yaw = yaw;
        e.headYaw = headYaw;
        e.prevPos = e.pos;
        e.prevPitch = e.pitch;
        e.prevYaw = e.yaw;
        e.prevHeadYaw = e.headYaw;
        e.lerp.steps = 0;
        e.hasQueued = false;
        e.haveNet = true;
        e.netPos = e.pos;
        e.netPitch = e.pitch;
        e.netYaw = e.yaw;
        e.netHeadYaw = e.headYaw;
        if (!e.flagsKnown || flags != 0)
            e.flags = flags;
        e.scale = scale;
        e.variant = variant;
        e.markVariant = markVariant;
        e.color = color;
        if (!e.javaEdition)
            RepairTntContact(e, itemCollider);
        ++e.moveSerial;
        ReviveLocked(e);
        byUnique[uid] = rid;
    }

    void EntityTracker::AddItem(uint64_t rid, int64_t uid, glm::dvec3 pos, const std::string& name, int count,
                                int aux, uint32_t blockRuntimeId, bool enchanted) {
        std::lock_guard lock(mutex);
        Entity& e = PrepareSpawnLocked(rid, uid, "minecraft:item");
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = "minecraft:item";
        e.isItem = true;
        e.pos = e.prevPos = pos;
        e.itemName = name;
        e.itemCount = count;
        e.itemAux = aux;
        e.itemBlock = blockRuntimeId;
        e.itemEnchanted = enchanted;
        e.scale = 1.0f;
        ++e.moveSerial;
        byUnique[uid] = rid;
        pickups.erase(rid);
    }

    bool EntityTracker::UpsertLocalActor(uint64_t rid, const LocalActor& actor) {
        std::lock_guard lock(mutex);
        if (!IsLocalActorId(rid) || !ValidLocalActor(actor))
            return false;
        const auto uid = static_cast<int64_t>(rid);
        auto it = entities.find(rid);
        if ((it != entities.end() && !it->second.localOnly) ||
            (byUnique.contains(uid) && byUnique.at(uid) != rid))
            return false;
        const bool fresh = it == entities.end() || it->second.type != actor.type;
        Entity& e = entities[rid];
        if (fresh) {
            e = Entity{};
            e.spawnSerial = NextSpawnSerial();
        }
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = actor.type;
        e.localOnly = true;
        e.prevPos = fresh ? glm::dvec3(actor.x, actor.y, actor.z) : e.pos;
        e.prevPitch = fresh ? actor.pitch : e.pitch;
        e.prevYaw = fresh ? actor.yaw : e.yaw;
        e.prevHeadYaw = fresh ? actor.headYaw : e.headYaw;
        e.pos = {actor.x, actor.y, actor.z};
        e.yaw = actor.yaw;
        e.pitch = actor.pitch;
        e.headYaw = actor.headYaw;
        e.variant = actor.variant;
        e.markVariant = actor.markVariant;
        e.color = actor.color;
        e.scale = actor.scale;
        e.nameTag = actor.nameTag;
        e.onGround = actor.onGround;
        e.molangVariables = actor.variables;
        e.moveSerial++;
        e.lerp.steps = 0;
        e.hasQueued = false;
        e.haveNet = false;
        // Local actors are visual only: they cannot be raycast, attacked or ridden on the server.
        e.boxSent = true;
        e.boxWidth = e.boxHeight = 0;
        byUnique[uid] = rid;
        return true;
    }

    bool EntityTracker::RemoveLocalActor(uint64_t rid) {
        std::lock_guard lock(mutex);
        auto it = entities.find(rid);
        if (it == entities.end() || !it->second.localOnly)
            return false;
        EraseActorLocked(rid);
        return true;
    }

    void EntityTracker::RemoveRuntime(uint64_t rid) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        EraseActorLocked(rid);
    }

    void EntityTracker::Remove(int64_t uid) {
        std::lock_guard lock(mutex);
        const auto it = byUnique.find(uid);
        if (it == byUnique.end())
            return;
        // Servers remove a collected item right after taking it; it stays until its pickup flight ends.
        if (pickups.contains(it->second))
            return;
        const uint64_t rid = it->second;
        byUnique.erase(it);
        // servers can remove an entity before its death animation has played out; keep it until then
        const auto entity = entities.find(rid);
        const auto died = deaths.find(rid);
        if (entity != entities.end() && entity->second.dying && died != deaths.end() &&
            NowMs() < died->second + kDeathMs) {
            corpses.insert(rid);
            return;
        }
        entities.erase(rid);
        deaths.erase(rid);
    }

    void EntityTracker::ReviveLocked(Entity& e) {
        e.dying = false;
        deaths.erase(e.runtimeId);
        corpses.erase(e.runtimeId);
    }

    void EntityTracker::MarkDyingLocked(Entity& e) {
        if (!e.dying)
            deaths[e.runtimeId] = NowMs();
        e.dying = true;
    }

    void EntityTracker::StepCorpsesLocked() const {
        if (corpses.empty())
            return;
        const double now = NowMs();
        for (auto it = corpses.begin(); it != corpses.end();) {
            const auto died = deaths.find(*it);
            if (died == deaths.end() || now >= died->second + kDeathMs) {
                entities.erase(*it);
                if (died != deaths.end())
                    deaths.erase(died);
                it = corpses.erase(it);
            } else
                ++it;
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

        // A contact packet can arrive between two client ticks. Resolve its
        // penetration before the renderer can interpolate a sunken TNT frame.
        bool RepairTntContact(Entity& e, const EntityTracker::ItemCollider& hit) {
            if (!hit || BallisticKind(e) != kPrimedTnt)
                return true;
            const double half = BallisticHalfWidth(e), height = BallisticHeight(e);
            const auto blocked = [&](const glm::dvec3& p) {
                return hit(p.x - half, p.y, p.z - half, p.x + half, p.y + height, p.z + half);
            };
            glm::dvec3 pos = e.pos;
            if (!blocked(pos))
                return true;
            if (!motion::ResolveSupportOverlap(pos, blocked))
                return false;
            e.pos = e.prevPos = pos;
            e.vel.y = std::max(0.0, e.vel.y);
            if (e.fallCorrection.y < 0.0)
                e.fallCorrection.y = 0.0;
            return true;
        }

        // A server position for a falling block or primed TNT: the simulated path is pulled onto it
        // over a few ticks instead of jumping, and a large miss (a teleport, a missed motion packet) snaps.
        bool ReceiveBallistic(Entity& e, const glm::dvec3& next, bool onGround) {
            if (!e.ticked || BallisticKind(e) == kNotBallistic)
                return false;
            const glm::dvec3 miss = next - e.pos;
            if (e.fallHaveServer && e.fallTicksSince > 0 && !e.fallMotionFresh && !onGround &&
                e.fallTicksSince <= motion::kMaxPredictionTicks && glm::dot(miss, miss) > 1.0) {
                // Far off, so the motion this client has is wrong: take it from the server's own path
                // (the mean over the gap, plus the gravity of half of it).
                const double n = static_cast<double>(e.fallTicksSince);
                glm::dvec3 v = (next - e.fallLastServer) / n;
                v.y -= 0.04 * n * 0.5;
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
            if (glm::dot(miss, miss) > 4.0) {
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
                        motion::EndVelocity(delta, e.projTicksSince, profile, e.projInLiquid);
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
                e.projMotionFresh = false;
                e.projHaveServer = true;
                e.projLastServer = next;
                e.projTicksSince = 0;
                e.projBlocked = false;
                e.projGrounded = onGround || stoppedSample;
                if (e.projGrounded)
                    e.vel = glm::dvec3(0.0);
                // Large corrections/impacts are authoritative; small discrepancies
                // are removed while the projectile continues flying, not by skipping a tick.
                if (e.projGrounded || e.arrowStopped || glm::dot(jump, jump) > 4.0) {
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
                e.projBlocked = false;
                e.projGrounded = onGround;
                if (IsProjectile(e) && (kind == EntityTracker::MoveKind::Place || farTeleport)) {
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
        Receive(e, next, SignedPitch(pitch), yaw, headYaw, kind, ticks, forceCompletion, onGround);
        e.onGround = onGround;
        RepairTntContact(e, itemCollider);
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
        const float nextPitch = SignedPitch(pitch.value_or(e.haveNet ? e.netPitch : e.pitch));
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
        if (it == entities.end()) return;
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
                e.pitch = e.netPitch = SignedPitch(*pitch);
            if (yaw)
                e.yaw = e.netYaw = *yaw;
            if (headYaw)
                e.headYaw = e.netHeadYaw = *headYaw;
            if (onGround && IsProjectile(e)) {
                e.projGrounded = true;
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
            RepairTntContact(e, itemCollider);
            return;
        }
        const bool keepContactY = !y && onGround && BallisticKind(e) == kPrimedTnt;
        const double lastWireY = e.netPos.y;
        const glm::dvec3 next(x ? *x : e.netPos.x,
                              y ? (e.isPlayer ? *y - kPlayerEye : *y) :
                                  (keepContactY ? e.pos.y : lastWireY),
                              z ? *z : e.netPos.z);
        Receive(e, next, pitch ? SignedPitch(*pitch) : e.netPitch, yaw ? *yaw : e.netYaw,
                headYaw ? *headYaw : e.netHeadYaw, teleport ? MoveKind::Teleport : MoveKind::Lerp, ticks,
                forceCompletion, onGround);
        if (keepContactY)
            e.netPos.y = lastWireY;
        e.onGround = onGround;
        RepairTntContact(e, itemCollider);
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
        e.pitch = e.netPitch = e.lerp.pitch = e.queued.pitch = SignedPitch(pitch);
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

    void EntityTracker::SetVehicle(int64_t riderUid, int64_t vehicleUid,
                                   std::optional<JavaPassengerSeat> seat) {
        std::lock_guard lock(mutex);
        const auto u = byUnique.find(riderUid);
        if (u == byUnique.end())
            return;
        const auto it = entities.find(u->second);
        if (it == entities.end())
            return;

        it->second.vehicleUid = vehicleUid;
        it->second.javaSeat = seat;
    }

#define PERLIN_ENTITY_SET(name, body)                                                                        \
    void EntityTracker::name {                                                                               \
        std::lock_guard lock(mutex);                                                                         \
        const auto it = entities.find(rid);                                                                  \
        if (it == entities.end())                                                                            \
            return;                                                                                          \
        Entity& e = it->second;                                                                              \
        body;                                                                                                \
    }
    PERLIN_ENTITY_SET(SetFlags(uint64_t rid, uint64_t flags), e.flags = flags; e.flagsKnown = true)
    PERLIN_ENTITY_SET(SetFlagsExtended(uint64_t rid, uint64_t flags), e.flagsExtended = flags)
    PERLIN_ENTITY_SET(SetCrawling(uint64_t rid, bool crawling), e.crawling = crawling)
    PERLIN_ENTITY_SET(SetScale(uint64_t rid, float scale), e.scale = scale)

    PERLIN_ENTITY_SET(SetBoundingBox(uint64_t rid, float width, float height),
                      if (width >= 0.0f) e.boxWidth = width;
                      if (height >= 0.0f) e.boxHeight = height; e.boxSent = true)
    PERLIN_ENTITY_SET(SetNameTag(uint64_t rid, const std::string& nameTag), e.nameTag = nameTag;
                      e.nameTagKnown = true)
    PERLIN_ENTITY_SET(SetAlwaysShowNameTag(uint64_t rid, bool alwaysShow), e.alwaysShowNameTag = alwaysShow)
    PERLIN_ENTITY_SET(SetScoreTag(uint64_t rid, const std::string& scoreTag), e.scoreTag = scoreTag)
    PERLIN_ENTITY_SET(SetVariant(uint64_t rid, std::optional<int> variant, std::optional<int> markVariant,
                                 std::optional<int> color),
                      if (variant) e.variant = *variant;
                      if (markVariant) e.markVariant = *markVariant; if (color) e.color = *color)
    PERLIN_ENTITY_SET(SetHealth(uint64_t rid, float health), e.health = health;
                      if (health <= 0.0f && !e.isItem) MarkDyingLocked(e);
                      else if (health > 0.0f && !corpses.contains(rid)) ReviveLocked(e))
    PERLIN_ENTITY_SET(SetAttribute(uint64_t rid, const std::string& name, float min, float value, float max),
                      if (e.attributes.size() < 64 ||
                          e.attributes.count(name))(e.attributes[name] = Entity::Attribute{min, value, max}))
    PERLIN_ENTITY_SET(SetTarget(uint64_t rid, int64_t targetUid), e.targetUid = targetUid)
    PERLIN_ENTITY_SET(SetOwner(uint64_t rid, int64_t ownerUid), e.ownerUid = ownerUid)
    PERLIN_ENTITY_SET(Die(uint64_t rid), MarkDyingLocked(e))
    PERLIN_ENTITY_SET(SetHeld(uint64_t rid, const std::string& item, int aux), e.mainHand = item;
                      e.mainHandAux = aux)
    PERLIN_ENTITY_SET(SetOffHand(uint64_t rid, const std::string& item, int aux), e.offHand = item;
                      e.offHandAux = aux)
    PERLIN_ENTITY_SET(
        SetArmor(uint64_t rid, int slot, const std::string& item, int64_t color, bool enchanted),
        if (slot >= 0 && slot < 4) {
            e.armor[slot] = item;
            e.armorColor[slot] = color;
            e.armorEnchanted[slot] = !item.empty() && enchanted;
        })
    PERLIN_ENTITY_SET(Hurt(uint64_t rid), e.hurtSerial++)
    PERLIN_ENTITY_SET(Swing(uint64_t rid), e.swingSerial++)
    PERLIN_ENTITY_SET(SetProperty(uint64_t rid, const std::string& key, float value), e.props[key] = value)
    PERLIN_ENTITY_SET(SetPropertyText(uint64_t rid, const std::string& key, const std::string& text),
                      e.propText[key] = text)
#undef PERLIN_ENTITY_SET

    void EntityTracker::SetSkin(const std::string& uuid, std::shared_ptr<const SkinData> skin, bool listed) {
        std::lock_guard lock(mutex);
        if (listed || skins.contains(uuid))
            skins[uuid] = skin;
        for (auto& [rid, e] : entities)
            if (e.isPlayer && e.uuid == uuid)
                e.skin = skin;
    }

    void EntityTracker::RemoveSkin(const std::string& uuid) {
        std::lock_guard lock(mutex);
        skins.erase(uuid);
    }

    bool EntityTracker::Find(uint64_t rid, Entity& out) const {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return false;
        out = it->second;
        return true;
    }

    bool EntityTracker::FindUnique(int64_t uid, Entity& out) const {
        std::lock_guard lock(mutex);
        const auto u = byUnique.find(uid);
        if (u == byUnique.end())
            return false;
        const auto it = entities.find(u->second);
        if (it == entities.end())
            return false;
        out = it->second;
        return true;
    }

    void EntityTracker::SetSelf(uint64_t rid, const std::string& uuid) {
        std::lock_guard lock(mutex);
        if (selfRuntime != rid) {
            if (const auto old = entities.find(selfRuntime); old != entities.end())
                old->second.isSelf = false;
        }
        selfRuntime = rid;
        selfUuid = uuid;
        const auto it = entities.find(rid);
        if (it != entities.end())
            it->second.isSelf = true;
    }

    void EntityTracker::SetViewer(uint64_t rid, glm::dvec3 feet) {
        std::lock_guard lock(mutex);
        viewerRuntime = rid;
        viewerFeet = feet;
    }

    void EntityTracker::Pickup(uint64_t rid, uint64_t collector) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        if (!it->second.isItem || pickups.contains(rid)) {
            if (!it->second.isItem) {
                EraseActorLocked(rid);
            }
            return;
        }
        pickups[rid] = {collector, NowMs(), it->second.pos};
    }

    void EntityTracker::StepPickupsLocked(std::vector<uint64_t>* finished) const {
        if (pickups.empty())
            return;
        const double now = NowMs();
        for (auto it = pickups.begin(); it != pickups.end();) {
            const auto item = entities.find(it->first);
            if (item == entities.end()) {
                it = pickups.erase(it);
                continue;
            }
            const double t = (now - it->second.startMs) / kPickupMs;
            if (t >= 1.0) {
                UnindexLocked(item->second);
                entities.erase(item);
                it = pickups.erase(it);
                continue;
            }
            glm::dvec3 target = it->second.from;
            const auto collector = entities.find(it->second.collector);
            if (viewerRuntime != 0 && it->second.collector == viewerRuntime)
                target = viewerFeet + glm::dvec3(0.0, 0.5, 0.0);
            else if (collector != entities.end())
                target = collector->second.pos + glm::dvec3(0.0, 0.5, 0.0);
            const double e = t * t;
            item->second.pos = it->second.from + (target - it->second.from) * e;
            item->second.scale = static_cast<float>(1.0 - t);
            ++it;
        }
        (void)finished;
    }

    void EntityTracker::Visit(const std::function<void(const Entity&)>& visit) const {
        std::lock_guard lock(mutex);
        for (const auto& [rid, e] : entities)
            visit(e);
    }

    void EntityTracker::Snapshot(std::vector<Entity>& out) const {
        std::lock_guard lock(mutex);
        StepPickupsLocked(nullptr);
        StepCorpsesLocked();
        out.resize(entities.size());
        size_t i = 0;
        for (const auto& [rid, e] : entities)
            out[i++] = e;
    }

    void EntityTracker::SnapshotCollision(std::vector<CollisionActor>& out) const {
        std::lock_guard lock(mutex);
        StepPickupsLocked(nullptr);
        StepCorpsesLocked();
        size_t i = 0;
        for (const auto& [rid, e] : entities) {
            if (i == out.size())
                out.emplace_back();
            if (CopyCollisionActor(e, out[i]))
                ++i;
        }
        out.resize(i);
    }

    void EntityTracker::SnapshotJavaCollisionBoxes(int64_t ridingUid, std::vector<physics::Box>& out,
                                                   java::Version version) const {
        const bool modern = version != java::Version::Release189;
        std::lock_guard lock(mutex);
        out.clear();
        for (const auto& [rid, e] : entities) {
            if (!e.javaEdition || e.dying || e.localOnly || rid == selfRuntime ||
                (ridingUid != 0 && e.uniqueId == ridingUid))
                continue;
            const bool solid = e.type == "minecraft:boat" || e.type == "minecraft:chest_boat" ||
                               e.type == "minecraft:shulker";
            if (version == java::Version::Release1201 && e.boxSent && solid) {
                const double radius = e.boxWidth * 0.5;
                out.push_back({e.pos.x - radius, e.pos.y, e.pos.z - radius, e.pos.x + radius,
                               e.pos.y + e.boxHeight, e.pos.z + radius});
            } else if (auto box =
                           physics::java189::SolidEntityBox(e.type, e.pos.x, e.pos.y, e.pos.z, modern)) {
                out.push_back(*box);
            }
        }
    }

    std::vector<Entity> EntityTracker::Snapshot() const {
        std::vector<Entity> out;
        Snapshot(out);
        return out;
    }

    size_t EntityTracker::Count() const {
        std::lock_guard lock(mutex);
        return entities.size();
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
            e.projMotionFresh = true;
            e.projMotionAge = 0;
            if (!e.projHaveServer) {
                e.projHaveServer = true;
                e.projLastServer = e.pos;
                e.projTicksSince = 0;
            }
            const bool moving = glm::dot(velocity, velocity) >= 1e-8;
            e.projGrounded = onGround.value_or(!moving);
            if (moving)
                e.projBlocked = false;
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

    void EntityTracker::SetProjectileLiquid(std::function<bool(double, double, double)> liquid) {
        std::lock_guard lock(mutex);
        projectileLiquid = std::move(liquid);
    }

    void EntityTracker::StepProjectileLocked(Entity& e) {
        e.projTicksSince = std::min(e.projTicksSince + 1, 1000000);
        e.projMotionAge = std::min(e.projMotionAge + 1, 1000000);
        const auto p = *motion::Profile(e.type, e.javaEdition);
        const auto blocked = [&](const glm::dvec3& at) {
            constexpr double r = 0.001;
            return itemCollider && itemCollider(at.x - r, at.y - r, at.z - r, at.x + r, at.y + r, at.z + r);
        };
        const auto sweep = [&](const glm::dvec3& from, const glm::dvec3& delta) {
            if (!itemCollider)
                return 1.0;
            constexpr double r = 0.001;
            const auto to = from + delta;
            if (!itemCollider(std::min(from.x, to.x) - r, std::min(from.y, to.y) - r,
                              std::min(from.z, to.z) - r, std::max(from.x, to.x) + r,
                              std::max(from.y, to.y) + r, std::max(from.z, to.z) + r))
                return 1.0;
            return motion::SweepFraction(from, delta, blocked);
        };
        // Small corrections cannot tunnel through geometry either. When a
        // prediction hits something, wait for the next authoritative sample.
        const glm::dvec3 correction = e.projCorrection * 0.5;
        if (glm::dot(correction, correction) > 1e-10) {
            const double fraction = sweep(e.pos, correction);
            e.pos += correction * fraction;
            e.projCorrection -= correction;
        } else
            e.projCorrection = glm::dvec3(0.0);
        if (e.arrowStopped || e.projGrounded || e.projBlocked ||
            std::min(e.projTicksSince, e.projMotionAge) > motion::kMaxPredictionTicks ||
            glm::dot(e.vel, e.vel) < 1e-10)
            return;
        e.projInLiquid = projectileLiquid && projectileLiquid(e.pos.x, e.pos.y, e.pos.z);
        const double fraction = sweep(e.pos, e.vel);
        e.pos += e.vel * fraction;
        if (fraction < 1.0) {
            e.projBlocked = true; // visual prediction only; server decides impact/bounce/despawn
            return;
        }
        e.vel = motion::AdvanceVelocity(e.vel, p, e.projInLiquid);
    }

    // Predict the Bedrock actor between position packets, retaining the server's
    // feet origin and sweeping each axis against real collision shapes.
    void EntityTracker::StepBallisticLocked(Entity& e) {
        e.fallTicksSince = std::min(e.fallTicksSince + 1, 1000000);
        const bool tnt = e.ballistic == kPrimedTnt;
        if (!itemCollider) {
            // Before collision is available, only show received positions.
            // Free-falling here creates permanent penetration on late chunk loads.
            if (e.fallHaveServer)
                e.pos = e.fallLastServer;
            e.fallCorrection = glm::dvec3(0.0);
            return;
        }
        const double half = BallisticHalfWidth(e), height = BallisticHeight(e);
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
        if (tnt && (!e.javaEdition || e.vel.y <= 0.0) && !RepairTntContact(e, itemCollider))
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
            e.vel.y -= 0.04;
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
        if (tnt) {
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

namespace perlin::entity {
    void EntityTracker::SetSleeping(uint64_t rid, bool sleeping, bool playerFlag) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        (playerFlag ? it->second.sleepPlayer : it->second.sleepExt) = sleeping;
        it->second.sleeping = it->second.sleepExt || it->second.sleepPlayer;
    }
}
