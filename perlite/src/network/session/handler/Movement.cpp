#include "world/actor/interaction/Boats.hpp"
#include "server/level/ActorWorlds.hpp"
#include "network/session/GameplayRules.hpp"
#include "network/session/Session.hpp"
#include "network/session/handler/Handlers.hpp"
#include "plugin/PluginEvents.hpp"
#include "server/blocks/BlockWorld.hpp"
#include "server/player/BlockTouch.hpp"
#include "server/player/Equipment.hpp"
#include "server/player/PlayerDamage.hpp"
#include "server/player/PlayerDeath.hpp"
#include "server/player/component/Effects.hpp"
#include "server/player/component/Fall.hpp"
#include "server/player/component/Flying.hpp"
#include "server/player/component/Crawling.hpp"
#include "server/player/component/Gliding.hpp"
#include "server/player/component/LookChanged.hpp"
#include "server/player/component/Sneaking.hpp"
#include "server/player/component/Stride.hpp"
#include "server/player/component/Swimming.hpp"
#include "server/player/component/WindLaunch.hpp"
#include "world/actor/projectile/ProjectileRules.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace perlin::server::handler {
    namespace {
        using Input = proto::InputData;

        bool has(const proto::PlayerAuthInputPacket& packet, Input input) {
            return std::ranges::find(packet.inputData, input) != packet.inputData.end();
        }

        // A stop wins over a start in the same packet.
        template <class Stance>
        bool toggle(const proto::PlayerAuthInputPacket& packet, Session& who, Input start, Input stop,
                    bool allowed = true) {
            const bool was = who.Is<Stance>();
            const bool is = allowed && !has(packet, stop) && (was || has(packet, start));
            who.Set<Stance>(is);
            return was != is;
        }

        // The hearts that a landing costs.
        float landingDamage(float fallen, int jumpBoost, uint32_t ground, bool sneaking) {
            float damage = std::ceil(fallen - 3.0f - static_cast<float>(jumpBoost) - 0.001f);
            if ((ground & touch::Cushion) != 0) {
                damage = std::ceil(damage * 0.2f);
            }
            if ((ground & touch::Bouncy) != 0 && !sneaking) {
                damage = 0;
            } else if ((ground & (touch::Bouncy | touch::Bed)) != 0) {
                damage = std::ceil(damage * 0.5f);
            }
            if ((ground & touch::BreaksFall) != 0) {
                damage = 0;
            }
            if ((ground & touch::Spikes) != 0 && fallen > 2.0f) {
                damage = std::ceil((fallen - 2.0f) * 2.0f);
            }
            return damage;
        }
    }

    bool moveByInput(const proto::PlayerAuthInputPacket& packet, Session& who, PluginEvents& events,
                     Equipment& equipment, ActorWorlds& actors) {
        const auto& at = packet.position;
        const bool possible = std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z) &&
                              std::isfinite(packet.pitch) && std::isfinite(packet.yaw) &&
                              std::abs(at.x) <= 3.0e7 && std::abs(at.z) <= 3.0e7 && std::abs(at.y) <= 1.0e5;
        if (!possible || !who.TakeInputTick(packet.tick)) {
            return false;
        }
        if (!who.AcceptMovement(at.x, at.y, at.z, has(packet, Input::HandledTeleport)))
            return false;
        auto& stride = who.Get<player::Stride>();
        stride.drop = who.Y();
        if (packet.predictedVehicle && packet.vehicleRotation) {
            auto& world = actors.In(who.DimensionId()).World();
            const auto entity = world.ctx().get<actor::Roster>().find(*packet.predictedVehicle);
            if (entity == entt::null || !world.all_of<actor::Boat>(entity) ||
                world.get<actor::Boat>(entity).driver != who.Id())
                return false;
            auto& pos = world.get<actor::Position>(entity);
            const auto& level = world.ctx().get<actor::Level>();
            const auto [pitch, yaw] = *packet.vehicleRotation;
            if (!std::isfinite(pitch) || !std::isfinite(yaw) || std::hypot(pos.x - at.x, pos.z - at.z) > 2.5 ||
                std::abs(pos.y - at.y) > 4 || !level.loaded(at.x, at.z) || level.solid(at.x, at.y + 0.3, at.z))
                return false;
            pos = {at.x, at.y, at.z};
            world.get<actor::Rotation>(entity) = {yaw, yaw, 0};
            who.SetPosition(at.x, at.y + Session::kEyeHeight, at.z, packet.pitch, packet.yaw);
            who.StopFalling();
        } else {
            who.SetPosition(at.x, at.y, at.z, packet.pitch, packet.yaw);
        }
        stride.drop -= who.Y();
        if (const bool sneaks = has(packet, Input::Sneaking); sneaks != who.Sneaking()) {
            who.Set<player::Sneaking>(sneaks);
            who.Put<player::LookChanged>();
        }
        if (!who.InGame()) {
            return false;
        }
        if (has(packet, Input::SwapOffhand)) {
            equipment.SwapHands(who);
        }
        if (who.MovedSinceReport()) {
            events.PlayerMove(who);
        }
        return !who.ChangingDimension() && !who.Dead();
    }

    void changeStance(const proto::PlayerAuthInputPacket& packet, Session& who) {
        // Camera-relative and gamepad input need not have a positive forward part.
        const auto pushes = [](const auto& stick) {
            return std::abs(stick.x) > 0.001f || std::abs(stick.z) > 0.001f;
        };
        const bool wantsSprint =
            who.Rules().sprint &&
            gameplay::SprintIntent(who.Sprinting(), has(packet, Input::StartSprinting),
                                   has(packet, Input::StopSprinting), has(packet, Input::Sprinting),
                                   pushes(packet.moveVector) || pushes(packet.analogueMoveVector));
        const bool modern = who.Rules().modernPostures;
        const bool swims = toggle<player::Swimming>(packet, who, Input::StartSwimming, Input::StopSwimming, modern);
        const bool glides = toggle<player::Gliding>(packet, who, Input::StartGliding, Input::StopGliding, modern);
        const bool crawls = toggle<player::Crawling>(packet, who, Input::StartCrawling, Input::StopCrawling, modern);
        toggle<player::Flying>(packet, who, Input::StartFlying, Input::StopFlying);
        if (!who.Get<player::GameMode>().Untouchable()) {
            who.Drop<player::Flying>();
        }
        if (swims || glides || crawls) {
            who.Put<player::LookChanged>();
        }
        who.SetSprinting(wantsSprint);
    }

    void moveAndFall(const proto::PlayerAuthInputPacket& packet, Session& who, const BlockWorld& blocks,
                     const BlockTouches& touches, PlayerDamage& damage) {
        auto& stride = who.Get<player::Stride>();
        stride.length = std::hypot(who.X() - stride.x, who.Z() - stride.z);
        stride.x = who.X();
        stride.z = who.Z();
        auto& fall = who.Get<player::Fall>();
        if (who.Get<player::GameMode>().Untouchable()) {
            who.StopFalling();
            fall.onGround = true;
            return;
        }
        const auto touching = [&](double above) {
            return touches.At(blocks, who.DimensionId(), who.X(), who.Y() - Session::kEyeHeight + above, who.Z());
        };
        const uint32_t feet = touching(0.1).value_or(0);
        const bool inWater = (feet & (touch::Water | touch::Bubbles)) != 0;
        const bool grounded = has(packet, Input::VerticalCollision) && stride.drop >= -0.0001;
        if (has(packet, Input::StartJumping)) {
            who.Exhaust(who.Sprinting() ? 0.2f : 0.05f);
        }
        if (stride.length < 2.0) {
            if (who.Is<player::Swimming>() || inWater) {
                who.Exhaust(static_cast<float>(0.01 * stride.length));
            } else if (who.Sprinting() && fall.onGround) {
                who.Exhaust(static_cast<float>(0.1 * stride.length));
            }
        }
        if (inWater || (feet & (touch::HoldsUp | touch::Lava)) != 0 || who.Is<player::Flying>() ||
            who.EffectLevel(player::effect::SlowFalling) > 0 ||
            who.EffectLevel(player::effect::Levitation) > 0) {
            who.StopFalling();
        } else if (who.Is<player::Gliding>()) {
            fall.distance = stride.drop < 0.5 ? 1.0f : fall.distance + static_cast<float>(stride.drop);
        } else if (stride.drop > 0 && (!grounded || !fall.onGround)) {
            // The last piece of a fall ends on the ground and still counts. Walking down a step does not.
            const auto* launch = who.Find<player::WindLaunch>();
            fall.distance += static_cast<float>(
                launch ? projectile_rules::ProtectedDescent(who.Y() + stride.drop, who.Y(), launch->y)
                       : stride.drop);
        }
        if (grounded) {
            const uint32_t ground = touching(-0.2).value_or(feet);
            const float hurt = landingDamage(fall.distance, who.EffectLevel(player::effect::JumpBoost),
                                             ground, who.Sneaking());
            if (!fall.onGround && hurt > 0) {
                damage.Deal(who, hurt, DamageCause::Fall, who.X(), who.Z());
            }
            who.StopFalling();
        }
        fall.onGround = grounded;
    }

    void moveWithoutInput(const proto::MovePlayerPacket& packet, Session& who) {
        if (who.AcceptMovement(packet.position.x, packet.position.y, packet.position.z, false))
            who.SetPosition(packet.position.x, packet.position.y, packet.position.z, packet.pitch, packet.yaw);
    }

    void respawn(const proto::RespawnPacket&, Session& who, PlayerDeath& death) {
        if (who.Dead()) {
            death.Respawn(who);
        } else {
            who.SendRespawn(who.X(), who.Y(), who.Z());
        }
    }
}
