#include "world/movement/java/1.8.9/Physics.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include "client/systems/actor/ActorRegistry.hpp"
#include "client/systems/actor/component/bedrock/LightningLifetime.hpp"
#include "client/systems/actor/component/java/ServerVehicle.hpp"
#include "client/systems/actor/component/shared/DroppedItem.hpp"
#include "client/systems/actor/component/shared/Falling.hpp"
#include "client/systems/actor/component/shared/Interpolation.hpp"
#include "client/systems/actor/component/shared/Projectile.hpp"
#include "client/systems/actor/component/shared/ServerPose.hpp"
#include "client/systems/actor/system/bedrock/BodySystem.hpp"
#include "client/systems/actor/system/shared/DroppedItemSystem.hpp"
#include "client/systems/actor/system/shared/FallingMotion.hpp"
#include "client/systems/actor/system/shared/InterpolationSystem.hpp"
#include "client/systems/actor/system/shared/ProjectileFlight.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "client/systems/mods/ActorWatch.hpp"
#include "util/Angles.hpp"
#include "util/SimClock.hpp"

#include <optional>

#include "client/systems/actor/EntityMotion.hpp"
#include "client/systems/actor/EntityTraits.hpp"
namespace perlin::entity {
    namespace motion {
        float SignedPitch(float degrees) {
            if (!std::isfinite(degrees))
                return 0.0f;
            return std::clamp(math::WrapDegrees(degrees), -90.0f, 90.0f);
        }

        glm::dvec3 BedrockRiderSeat(glm::dvec3 vehicleFeet, bool playerVehicle, float vehicleYaw,
                                    const std::array<float, 3>& offset, bool playerRider) {
            const auto [x, y, z] = offset;
            const double yaw = glm::radians(static_cast<double>(vehicleYaw));
            const double cosine = std::cos(yaw), sine = std::sin(yaw);
            // The wire measures between positions, and the position of a player is its eye.
            const double eyes = (playerVehicle ? kPlayerEye : 0.0) - (playerRider ? kPlayerEye : 0.0);
            return vehicleFeet + glm::dvec3(x * cosine - z * sine, y + eyes, x * sine + z * cosine);
        }

        glm::dvec3 BedrockPlayerSeat(glm::dvec3 vehiclePos, float vehicleYaw,
                                     const std::array<float, 3>& offset) {
            return BedrockRiderSeat(vehiclePos, false, vehicleYaw, offset, true);
        }

        double VehicleHeight(const Entity& vehicle) {
            if (vehicle.javaEdition)
                return 0.0;
            if (TraitsOf(vehicle.type).paddles)
                return 0.375;
            return vehicle.type.starts_with("minecraft:") && vehicle.type.ends_with("minecart") ? 0.35 : 0.0;
        }

        std::optional<std::array<float, 3>> DefaultBoatSeat(const Entity& vehicle) {
            if (vehicle.javaEdition)
                return std::nullopt;
            const bool chest = vehicle.type == "minecraft:chest_boat";
            if (!chest && vehicle.type != "minecraft:boat")
                return std::nullopt;
            const float y = (vehicle.variant == 7 ? 0.1f : -0.2f) + 1.22001f;
            return std::array<float, 3>{chest ? 0.2f : 0.0f, y, 0.0f};
        }

        void PlaceVehicleModel(Entity& vehicle) {
            const double height = VehicleHeight(vehicle);
            vehicle.pos.y -= height;
            vehicle.prevPos.y -= height;
            if (vehicle.javaEdition || !TraitsOf(vehicle.type).paddles)
                return;
            // A Bedrock boat at yaw 0 heads along X.
            for (float* yaw : {&vehicle.yaw, &vehicle.prevYaw, &vehicle.bodyYaw, &vehicle.prevBodyYaw})
                *yaw -= 90.0f;
        }

        static void receive(entt::registry& world, entt::entity actor, const ActorPose& next,
                            EntityTracker::MoveKind kind, uint64_t ticks, bool forceCompletion,
                            bool onGround) {
            auto& transform = world.get<Transform>(actor);
            auto& previous = world.get<PreviousTransform>(actor);
            auto& velocity = world.get<Velocity>(actor);
            world.emplace_or_replace<ServerPose>(actor, next);
            const bool ticked = world.all_of<Ticked>(actor);
            const glm::dvec3 jump = next.pos - transform.pos;
            const bool restart = kind == EntityTracker::MoveKind::Place ||
                                 (kind == EntityTracker::MoveKind::Teleport && glm::dot(jump, jump) >= 0.25);
            auto* falling = world.try_get<Falling>(actor);
            auto* projectile = world.try_get<Projectile>(actor);
            // A projectile always starts where it was spawned, even if its first move comes along with it.
            if (!restart && (projectile || (ticked && falling))) {
                world.remove<Interpolation>(actor);
                if (falling)
                    receiveFalling(transform, previous, velocity, *falling, next.pos, onGround);
                else
                    receiveProjectile(world.get<ProjectileView>(actor), transform, previous, velocity,
                                      *projectile, next.pos, onGround);
                transform.pitch = next.pitch;
                transform.yaw = next.yaw;
                transform.headYaw = next.headYaw;
            } else if (restart || !ticked) {
                world.remove<Interpolation>(actor);
                if (projectile)
                    placeProjectile(world.get<ProjectileView>(actor), velocity, *projectile, next.pos,
                                    onGround);
                if (falling)
                    placeFalling(velocity, *falling, next.pos, onGround);
                transform = {next};
                previous.set(next);
            } else {
                const int steps = ticks >= 4 ? static_cast<int>(std::min<uint64_t>(ticks, 1000)) : 3;
                const bool mob = world.get<Actor>(actor).isPlayer || world.all_of<MobMotion>(actor);
                interpolateTo(world, actor, next, steps, mob, forceCompletion);
            }
        }
    }

    void EntityTracker::Move(uint64_t rid, glm::dvec3 pos, float pitch, float yaw, float headYaw,
                             bool onGround, MoveKind kind, uint64_t ticks, bool forceCompletion) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        if (auto* item = world.try_get<DroppedItem>(actor)) {
            receiveDroppedItem(world.get<Velocity>(actor), *item, pos, onGround);
            actors->set<OnGround>(actor, onGround);
            return;
        }
        Actor& e = world.get<Actor>(actor);
        const glm::dvec3 next = e.isPlayer ? glm::dvec3(pos.x, pos.y - kPlayerEye, pos.z) : pos;
        const glm::dvec3 jump = next - world.get<Transform>(actor).pos;
        if (e.isPlayer && glm::dot(jump, jump) > 2.25 && !world.all_of<Corpse>(actor))
            world.remove<Death>(actor);
        motion::receive(world, actor, {next, motion::SignedPitch(pitch), yaw, headYaw}, kind, ticks,
                        forceCompletion, onGround);
        actors->set<OnGround>(actor, onGround);
        actors->settleTnt(actor);
        ++world.get<MoveSerial>(actor).moveSerial;
        mods::ActorWatch::Get().Moved(rid, next, yaw, onGround);
    }

    void EntityTracker::MoveJava(uint64_t rid, glm::dvec3 position, bool relative, bool hasPosition,
                                 std::optional<float> yaw, std::optional<float> pitch, bool onGround) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        auto& transform = world.get<Transform>(actor);
        const auto* server = world.try_get<ServerPose>(actor);
        const ActorPose base = server ? static_cast<const ActorPose&>(*server) : transform;
        ActorPose next{hasPosition && !relative ? position : base.pos,
                       motion::SignedPitch(pitch.value_or(base.pitch)), yaw.value_or(base.yaw), base.headYaw};
        if (hasPosition && relative)
            next.pos += position;
        if (auto* item = world.try_get<DroppedItem>(actor)) {
            world.emplace_or_replace<ServerPose>(actor,
                                                 ActorPose{next.pos, base.pitch, base.yaw, base.headYaw});
            receiveDroppedItem(world.get<Velocity>(actor), *item, next.pos, onGround);
            actors->set<OnGround>(actor, onGround);
            return;
        }
        // A rotation-only packet is not a position correction for a moving projectile.
        auto* projectile = world.try_get<Projectile>(actor);
        if (!hasPosition && (projectile || world.all_of<Falling>(actor))) {
            transform.yaw = next.yaw;
            transform.pitch = next.pitch;
            world.emplace_or_replace<ServerPose>(actor, next);
            actors->set<OnGround>(actor, onGround);
            if (onGround && projectile) {
                world.get<ProjectileView>(actor).projGrounded = true;
                stopProjectile(world.get<Velocity>(actor), *projectile);
            }
            return;
        }
        if (auto* vehicle = world.try_get<ServerVehicle>(actor); vehicle && !vehicle->steered) {
            const auto uid = world.get<Actor>(actor).uniqueId;
            const bool ridden = std::ranges::any_of(world.view<Actor>().each(), [uid](const auto& other) {
                return std::get<1>(other).vehicleUid == uid;
            });
            // A boat with a rider jumps to where the server puts it.
            const bool jumps = vehicle->drifts && ridden && hasPosition && !relative;
            if (jumps)
                vehicle->motion = {};
            world.get<Velocity>(actor).vel = vehicle->motion;
            motion::receive(world, actor, next, jumps ? MoveKind::Place : MoveKind::Lerp, vehicle->steps,
                            false, onGround);
        } else {
            const glm::dvec3 sent = next.pos;
            const auto distance = glm::abs(sent - transform.pos);
            // 1.8.9 ignores the position of a teleport that is closer than the server can say.
            const bool here = actors->release189 && hasPosition && !relative && distance.x < 0.03125 &&
                              distance.y < 0.015625 && distance.z < 0.03125;
            if (here)
                next.pos = transform.pos;
            motion::receive(world, actor, next, MoveKind::Lerp, 3, false, onGround);
            world.get<ServerPose>(actor).pos = sent;
            next.pos = sent;
        }
        actors->set<OnGround>(actor, onGround);
        ++world.get<MoveSerial>(actor).moveSerial;
        mods::ActorWatch::Get().Moved(rid, next.pos, next.yaw, onGround);
    }

    void EntityTracker::CorrectJavaVehicle(uint64_t rid, glm::dvec3 pos, float yaw, float pitch) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        auto& transform = world.get<Transform>(actor);
        auto& previous = world.get<PreviousTransform>(actor);
        const auto* server = world.try_get<ServerPose>(actor);
        world.emplace_or_replace<ServerPose>(
            actor, ActorPose{pos, pitch, yaw, server ? server->headYaw : transform.headYaw});
        world.remove<Interpolation>(actor);
        transform.pos = previous.prevPos = pos;
        transform.yaw = previous.prevYaw = yaw;
        transform.pitch = previous.prevPitch = pitch;
        if (auto* motion = world.try_get<JavaMotion>(actor))
            ++motion->javaVehicleCorrectionSerial;
        ++world.get<MoveSerial>(actor).moveSerial;
    }

    void EntityTracker::SetJavaKnockbackResistance(uint64_t rid, double value) {
        const auto actor = actors->find(rid);
        if (actor == entt::null || !std::isfinite(value))
            return;
        if (auto* motion = actors->world.try_get<JavaMotion>(actor))
            motion->javaKnockbackResistance = std::clamp(value, 0.0, 1.0);
    }

    bool EntityTracker::PredictJavaImpulse(const Entity& target, glm::dvec3 velocity) {
        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z))
            return false;

        const auto actor = actors->find(target.runtimeId);
        if (actor == entt::null)
            return false;

        auto& world = actors->world;
        auto* motion = world.try_get<JavaMotion>(actor);
        auto& current = world.get<Velocity>(actor).vel;
        if (!motion || world.get<Actor>(actor).spawnSerial != target.spawnSerial ||
            world.get<MoveSerial>(actor).moveSerial != target.moveSerial ||
            motion->javaMotionSerial != target.javaMotionSerial || current != target.vel ||
            motion->javaKnockbackResistance != target.javaKnockbackResistance)
            return false;

        current = velocity;
        ++motion->javaMotionSerial;
        return true;
    }

    bool EntityTracker::PredictJavaVehicle(const Entity& mount, glm::dvec3 pos, glm::dvec3 velocity,
                                           float yaw, float pitch, bool ground,
                                           std::optional<std::array<bool, 2>> paddles) {
        const auto actor = actors->find(mount.runtimeId);
        if (actor == entt::null)
            return false;
        auto& world = actors->world;
        const auto* motion = world.try_get<JavaMotion>(actor);
        if (world.get<Actor>(actor).spawnSerial != mount.spawnSerial ||
            (motion && motion->javaVehicleCorrectionSerial != mount.javaVehicleCorrectionSerial))
            return false;

        if (paddles) {
            auto& props = world.get_or_emplace<Properties>(actor).props;
            props.Set("java_left_paddle", (*paddles)[0] ? 1.f : 0.f);
            props.Set("java_right_paddle", (*paddles)[1] ? 1.f : 0.f);
        }

        auto& transform = world.get<Transform>(actor);
        transform.pos = pos;
        transform.yaw = yaw;
        transform.pitch = pitch;
        world.get<Velocity>(actor).vel = velocity;
        actors->set<OnGround>(actor, ground);
        world.remove<Interpolation>(actor);
        if (auto* vehicle = world.try_get<ServerVehicle>(actor))
            vehicle->steered = true;
        return true;
    }

    void EntityTracker::RotateJavaHead(uint64_t rid, float head) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->turnHead(actor, head);
    }

    void EntityTracker::SetJavaPlayerInfo(const std::string& uuid, const std::string& name, int mode) {
        for (auto [actor, e] : actors->world.view<Actor>().each())
            if (e.isPlayer && e.uuid == uuid) {
                actors->set<JavaMotion>(actor, true);
                if (!name.empty())
                    e.name = name;
                if (mode >= 0)
                    e.spectator = mode == 3;
            }
    }

    void EntityTracker::SetJavaSkinParts(uint64_t rid, uint8_t parts) {
        if (auto* e = FindActor(rid))
            e->javaSkinParts = parts & 0x7f;
    }

    void EntityTracker::MoveDelta(uint64_t rid, const double* x, const double* y, const double* z,
                                  const float* pitch, const float* yaw, const float* headYaw, bool onGround,
                                  bool teleport, uint64_t ticks, bool forceCompletion) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        auto& transform = world.get<Transform>(actor);
        if (auto* item = world.try_get<DroppedItem>(actor)) {
            const auto& pos = transform.pos;
            receiveDroppedItem(world.get<Velocity>(actor), *item,
                               glm::dvec3(x ? *x : pos.x, y ? *y : pos.y, z ? *z : pos.z), onGround);
            actors->set<OnGround>(actor, onGround);
            return;
        }
        Actor& e = world.get<Actor>(actor);
        auto& server = world.get_or_emplace<ServerPose>(actor, transform);
        // Rotation-only deltas must not reset prediction or pull a projectile
        // back to its previous positional sample.
        auto* projectile = world.try_get<Projectile>(actor);
        auto* falling = world.try_get<Falling>(actor);
        if (!x && !y && !z && (projectile || falling)) {
            auto& velocity = world.get<Velocity>(actor);
            if (pitch)
                transform.pitch = server.pitch = motion::SignedPitch(*pitch);
            if (yaw)
                transform.yaw = server.yaw = *yaw;
            if (headYaw)
                transform.headYaw = server.headYaw = *headYaw;
            if (onGround && projectile) {
                world.get<ProjectileView>(actor).projGrounded = true;
                stopProjectile(velocity, *projectile);
            }
            if (falling) {
                falling->serverGrounded = onGround;
                if (onGround) {
                    if (!falling->tnt)
                        transform.pos.y = world.get<PreviousTransform>(actor).prevPos.y = server.pos.y;
                    velocity.vel.y = falling->correction.y = 0.0;
                }
            }
            actors->set<OnGround>(actor, onGround);
            actors->settleTnt(actor);
            return;
        }
        const bool keepContactY = !y && onGround && falling && falling->tnt;
        const double lastWireY = server.pos.y;
        const ActorPose next{
            {x ? *x : server.pos.x,
             y ? (e.isPlayer ? *y - kPlayerEye : *y) : (keepContactY ? transform.pos.y : lastWireY),
             z ? *z : server.pos.z},
            pitch ? motion::SignedPitch(*pitch) : server.pitch,
            yaw ? *yaw : server.yaw,
            headYaw ? *headYaw : server.headYaw};
        motion::receive(world, actor, next, teleport ? MoveKind::Teleport : MoveKind::Lerp, ticks,
                        forceCompletion, onGround);
        if (keepContactY)
            server.pos.y = lastWireY;
        actors->set<OnGround>(actor, onGround);
        actors->settleTnt(actor);
        ++world.get<MoveSerial>(actor).moveSerial;
        mods::ActorWatch::Get().Moved(rid, next.pos, next.yaw, onGround);
    }

    void EntityTracker::RotateHead(uint64_t rid, float pitch, float headYaw, bool onGround) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        auto& server = world.get_or_emplace<ServerPose>(actor, world.get<Transform>(actor));
        server.pitch = motion::SignedPitch(pitch);
        server.headYaw = headYaw;
        turnTo(world, actor, server);
        actors->set<OnGround>(actor, onGround);
        ++world.get<MoveSerial>(actor).moveSerial;
    }

    void EntityTracker::Drive(uint64_t rid, glm::dvec3 pos, float pitch, float yaw, bool onGround) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        const ActorPose pose{pos, motion::SignedPitch(pitch), yaw, yaw};
        world.get<Transform>(actor) = {pose};
        world.emplace_or_replace<ServerPose>(actor, pose);
        world.remove<Interpolation>(actor);
        world.emplace_or_replace<Driven>(actor);
        actors->set<OnGround>(actor, onGround);
        if (world.all_of<MobMotion>(actor))
            moveBody(world.get<Actor>(actor), pose, world.get<PreviousTransform>(actor),
                     world.all_of<HurtTime>(actor), world.get<MobMotion>(actor),
                     world.get<BodyControl>(actor));
        ++world.get<MoveSerial>(actor).moveSerial;
    }

    std::optional<glm::dvec3> EntityTracker::ServerPosition(uint64_t rid) const {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return std::nullopt;
        if (const auto* item = actors->world.try_get<DroppedItem>(actor); item && item->server)
            return item->server->pos;
        const auto* server = actors->world.try_get<ServerPose>(actor);
        return server ? std::optional(server->pos) : std::nullopt;
    }

    std::optional<ActorPose> EntityTracker::ServerPoseOf(uint64_t rid) const {
        const auto actor = actors->find(rid);
        const auto* server = actor != entt::null ? actors->world.try_get<ServerPose>(actor) : nullptr;
        return server ? std::optional<ActorPose>(*server) : std::nullopt;
    }

    void EntityTracker::UseJavaSystems(java::Version version) {
        actors->systems = javaActorSystems(version);
        actors->release189 = version == java::Version::Release189;
    }

    void EntityTracker::TickInterpolation() {
        auto& world = actors->world;
        const uint64_t tick = ++world.ctx().get<WorldClock>().ticks;
        // A server removal can end the effect sooner. Retire a stale strike before taking
        // the actor snapshot used for both the bolt geometry and the sky flash.
        const auto lightning = world.view<const LightningLifetime>();
        for (const auto actor : lightning) {
            if (tick >= lightning.get<const LightningLifetime>(actor).expiresAtTick)
                actors->destroy(actor);
        }
        ecs::run(actors->systems, world);
    }

    void EntityTracker::PushBoat(uint64_t rid, glm::dvec3 velocity) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        const auto* vehicle = actors->world.try_get<ServerVehicle>(actor);
        if (vehicle && vehicle->drifts)
            actors->world.get<Velocity>(actor).vel += velocity;
    }

    void EntityTracker::SetMotion(uint64_t rid, glm::dvec3 velocity, std::optional<bool> onGround) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;

        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z) ||
            glm::dot(velocity, velocity) > 4096.0)
            return;
        auto& world = actors->world;
        auto& moving = world.get<Velocity>(actor);
        moving.vel = velocity;
        if (auto* vehicle = world.try_get<ServerVehicle>(actor))
            vehicle->motion = velocity;
        auto* java = world.try_get<JavaMotion>(actor);
        if (java)
            ++java->javaMotionSerial;

        if (onGround)
            actors->set<OnGround>(actor, *onGround);
        if (auto* falling = world.try_get<Falling>(actor)) {
            falling->motionFresh = true;
            if (onGround)
                falling->serverGrounded = *onGround;
            else if (velocity.y > 1e-6)
                falling->serverGrounded = false;
            if (falling->serverGrounded)
                moving.vel.y = 0.0;
        }
        if (auto* projectile = world.try_get<Projectile>(actor))
            launchProjectile(world.get<ProjectileView>(actor), world.get<Transform>(actor).pos, moving,
                             *projectile, onGround.value_or(false), java != nullptr);
        if (world.get<Actor>(actor).isItem)
            world.get_or_emplace<DroppedItem>(actor);
    }

    void EntityTracker::SetFuseLength(uint64_t rid, int ticks) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        actors->world.emplace_or_replace<Fuse>(actor, std::clamp(ticks, -1, 72000));
    }

    void EntityTracker::ArrowShake(uint64_t rid) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        auto* projectile = world.try_get<Projectile>(actor);
        if (!projectile || !projectile->arrow)
            return;
        auto& view = world.get<ProjectileView>(actor);
        view.arrowShakeTicks = 7;
        view.arrowStopped = true;
        projectile->motionFresh = false;
        stopProjectile(world.get<Velocity>(actor), *projectile);
    }

    void EntityTracker::SetItemCollider(ItemCollider hit) {
        actors->world.ctx().get<BlockCollision>().hits = std::move(hit);
    }

    void EntityTracker::SetPredictionTerrain(motion::Terrain world) {
        actors->world.ctx().get<BlockCollision>().terrain = std::move(world);
    }
}
