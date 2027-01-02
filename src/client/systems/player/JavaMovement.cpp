#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/player/ArmorFlight.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/player/MovementState.hpp"
#include "client/systems/player/component/shared/ArmorFlyEnabled.hpp"
#include "client/systems/player/component/shared/Blind.hpp"
#include "client/systems/player/component/shared/FlightRequest.hpp"
#include "client/systems/player/component/shared/FlightToggleEnabled.hpp"
#include "client/systems/player/component/shared/ForwardPush.hpp"
#include "client/systems/player/component/shared/GlideRequest.hpp"
#include "client/systems/player/component/shared/Hungry.hpp"
#include "client/systems/player/component/shared/JumpInput.hpp"
#include "client/systems/player/component/shared/Passenger.hpp"
#include "client/systems/player/component/shared/SneakInput.hpp"
#include "client/systems/player/component/shared/Sneaking.hpp"
#include "client/systems/player/component/shared/Spectator.hpp"
#include "client/systems/player/component/shared/SprintInput.hpp"
#include "client/systems/player/component/shared/SprintTap.hpp"
#include "client/systems/player/component/shared/Sprinting.hpp"
#include "client/systems/player/component/shared/StickInput.hpp"
#include "client/systems/player/component/java/ArmorPerks.hpp"
#include "client/systems/player/component/java/Asleep.hpp"
#include "client/systems/player/component/java/AttachedRockets.hpp"
#include "client/systems/player/component/java/BoatPassenger.hpp"
#include "client/systems/player/component/java/DolphinsGrace.hpp"
#include "client/systems/player/component/java/FlySpeed.hpp"
#include "client/systems/player/component/java/HorseJump.hpp"
#include "client/systems/player/component/shared/Immobile.hpp"
#include "client/systems/player/component/java/JumpBoost.hpp"
#include "client/systems/player/component/java/JumpCooldown.hpp"
#include "client/systems/player/component/java/Landed.hpp"
#include "client/systems/player/component/java/Levitation.hpp"
#include "client/systems/player/component/java/LookPitch.hpp"
#include "client/systems/player/component/java/MovingBlocks.hpp"
#include "client/systems/player/component/java/Player.hpp"
#include "client/systems/player/component/java/RowedBoat.hpp"
#include "client/systems/player/component/java/ServerGliding.hpp"
#include "client/systems/player/component/java/SlowFalling.hpp"
#include "client/systems/player/component/java/SlowedByItem.hpp"
#include "client/systems/player/component/java/SprintTimer.hpp"
#include "client/systems/player/component/java/StuckInBlock.hpp"
#include "client/systems/player/component/java/Terrain.hpp"
#include "client/systems/player/component/java/Vehicle.hpp"
#include "client/systems/player/component/java/VehicleMove.hpp"
#include "client/systems/player/system/java/LidPush.hpp"
#include "world/movement/LidWorld.hpp"

#include "network/bedrock/PlayerConstants.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <optional>

namespace perlin {
    using namespace player_movement;
    void LocalPlayer::SyncJavaRotation(const Camera& camera) {
        // Another system (a mod, a server camera or the S08 path) moved the camera.
        if (camera.yaw != javaCameraYaw || camera.pitch != javaCameraPitch) {
            javaYaw = camera.yaw - 90.0f;
            javaPitch = BedrockPitch(camera.pitch);
            javaCameraYaw = camera.yaw;
            javaCameraPitch = camera.pitch;
        }
    }

    void LocalPlayer::JavaLook(Camera& camera, float yawDegrees, float pitchDegrees, float degreesPerCount, bool continuous) {
        SyncJavaRotation(camera);
        // Recover the GameSettings slider value: degreesPerCount = (s*0.6+0.2)^3*8*0.15.
        const double wanted = std::clamp(static_cast<double>(degreesPerCount) / 0.15 / 8.0, 1e-9, 1e9);
        const float slider = static_cast<float>(std::clamp((std::cbrt(wanted) - 0.2) / 0.6, 0.0, 1.0));
        const float f = slider * 0.6f + 0.2f;
        const float f1 = f * f * f * 8.0f;
        const double step = static_cast<double>(f1) * 0.15;
        const auto count = turnSteps.take({yawDegrees, pitchDegrees}, step, continuous);
        if (count.yaw == 0.0 && count.pitch == 0.0)
            return;
        const float f2 = static_cast<float>(count.yaw) * f1;
        const float f3 = static_cast<float>(count.pitch) * f1;
        javaYaw = static_cast<float>(static_cast<double>(javaYaw) + static_cast<double>(f2) * 0.15);
        javaPitch = static_cast<float>(static_cast<double>(javaPitch) - static_cast<double>(f3) * 0.15);
        javaPitch = std::clamp(javaPitch, -90.0f, 90.0f);
        camera.yaw = javaYaw + 90.0f;
        camera.pitch = -javaPitch;
        javaCameraYaw = camera.yaw;
        javaCameraPitch = camera.pitch;
    }

    namespace {
        movement::JavaVehicle DescribeVehicle(const java::GameSession& session, const InputManager& input,
                                              const std::optional<entity::Entity>& mount, float forward,
                                              float strafe) {
            using Kind = movement::JavaVehicle::Kind;
            movement::JavaVehicle vehicle;
            if (!mount)
                return vehicle;
            if (session.javaPlayer.RidingHorse())
                vehicle.kind = Kind::Horse;
            else if (mount->type == "minecraft:boat")
                vehicle.kind = Kind::Boat;
            else if (mount->type == "minecraft:chest_boat")
                vehicle.kind = Kind::ChestBoat;
            vehicle.driven = session.Movement().RidingAsDriver();
            vehicle.steering = {
                input.IsDown(Action::Left) || strafe < 0, input.IsDown(Action::Right) || strafe > 0,
                input.IsDown(Action::Forward) || forward > 0, input.IsDown(Action::Back) || forward < 0};
            vehicle.runtime = mount->runtimeId;
            vehicle.spawn = mount->spawnSerial;
            vehicle.corrections = mount->javaVehicleCorrectionSerial;
            vehicle.position = mount->pos;
            vehicle.velocity = mount->vel;
            vehicle.yaw = mount->yaw;
            vehicle.pitch = mount->pitch;
            vehicle.onGround = mount->onGround;
            const auto weightless = mount->props.find("java_no_gravity");
            vehicle.weightless = weightless != mount->props.end() && weightless->second != 0;
            vehicle.bamboo = mount->variant == 8;
            vehicle.passenger = session.javaPlayer.PassengerIndex();
            vehicle.passengers = session.javaPlayer.PassengerCount();
            return vehicle;
        }
    }

    void LocalPlayer::ResetJavaMovement() {
        actors.remove<movement::BoatPassenger, movement::JumpCooldown, movement::RowedBoat,
                      movement::SprintTap, movement::SprintTimer, movement::JavaStuckInBlock>(self);
        movement::resetComponents(actors, self, movement::JavaPlayer{});
    }

    void LocalPlayer::ReadJavaInput(const java::GameSession& session, const InputManager& input,
                                    const std::optional<entity::Entity>& mount) {
        // GuiDownloadTerrain releases every key.
        const bool keys = !session.javaPlayer.BehindTerrainScreen();
        const bool riding = session.Movement().RidingUid() != 0;
        const bool commanded = input.Commanded(Action::Sneak).has_value();
        const bool sneak =
            keys && (sneakToggle && !commanded ? sneakLatch : input.IsDown(Action::Sneak));
        const bool jump = keys && input.IsDown(Action::Jump);
        actors.get<movement::JumpInput>(self).update(jump);
        actors.get<movement::SneakInput>(self).update(sneak);
        actors.get<movement::SprintInput>(self).update(
            keys && !session.World().betaWorld && (sprintToggle && !commanded ? (sprintLatch || input.InjectedDown(Action::Sprint))
                                  : input.IsDown(Action::Sprint)));

        const movement::StickInput stick{keys ? input.Axis(Action::Forward, Action::Back) : 0.0f,
                                         keys ? input.Axis(Action::Right, Action::Left) : 0.0f};
        actors.emplace_or_replace<movement::StickInput>(self, stick);
        // 1.8.9 keeps using the item until runTick releases it, even behind a screen.
        movement::setFlag<movement::SlowedByItem>(
            actors, self,
            !session.World().betaWorld && itemSlow && (input.IsDown(Action::Use) || session.Rules().settlesUseInTick) &&
                (!itemSlowUntil || tickCounter < itemSlowUntil) && !riding);
        actors.emplace_or_replace<movement::JavaFlySpeed>(self, session.Player().FlySpeed());

        int jumpBoost = 0, levitation = 0;
        bool blind = false, slowFalling = false, dolphinsGrace = false;
        for (const auto& effect : session.Player().EffectsAt(session.Movement().LastAuthTick())) {
            if (effect.id == 8)
                jumpBoost = effect.amplifier + 1;
            if (effect.id == 15)
                blind = true;
            if (effect.id == 25)
                levitation = effect.amplifier + 1;
            if (effect.id == 28)
                slowFalling = true;
            if (effect.id == 30)
                dolphinsGrace = true;
        }
        if (jumpBoost != 0)
            actors.emplace_or_replace<movement::JumpBoost>(self, jumpBoost);
        else
            actors.remove<movement::JumpBoost>(self);
        if (levitation > 0)
            actors.emplace_or_replace<movement::Levitation>(self, levitation);
        else
            actors.remove<movement::Levitation>(self);
        movement::setFlag<movement::SlowFalling>(actors, self, slowFalling);
        movement::setFlag<movement::DolphinsGrace>(actors, self, dolphinsGrace);
        movement::setFlag<movement::Blind>(actors, self, blind);
        actors.emplace_or_replace<movement::LookPitch>(self, javaPitch);
        if (riding)
            actors.emplace_or_replace<movement::JavaVehicle>(
                self, DescribeVehicle(session, input, mount, stick.forward, stick.strafe));
        else
            actors.remove<movement::JavaVehicle>(self);
    }

    void LocalPlayer::ReadJavaPlayer(const java::GameSession& session) {
        const bool asleep = session.Player().Sleeping();
        const bool spectator = session.Spectator();
        const bool mayFly = session.Player().MayFly();
        const auto& vitals = session.Player().vitals;
        const auto flag = [&]<class Flag>(Flag, bool on) {
            movement::setFlag<Flag>(actors, self, on);
        };
        flag(movement::Asleep{}, asleep);
        flag(movement::Immobile{}, asleep || session.javaWorld.CameraEntity());
        flag(movement::Spectator{}, spectator);
        flag(movement::FlightToggleEnabled{}, mayFly && !spectator);
        flag(movement::Hungry{}, vitals.known && vitals.hunger <= 6 && !mayFly);
        flag(movement::ServerGliding{}, session.Player().ServerGliding());
        flag(movement::ArmorFlyEnabled{}, EnablesFlight(session.Carried().inventory.armor[1]));
        // EntityPlayerSP.isSneaking: movementInput.sneak && !sleeping.
        flag(movement::Sneaking{}, actors.get<movement::SneakInput>(self).held && !asleep);

        actors.emplace_or_replace<java::MovementAttribute>(self, session.javaPlayer.SpeedAttribute());
        actors.emplace_or_replace<movement::ArmorPerks>(
            self, movement::ArmorPerks{
                      .depthStrider = session.Carried().WaterWalkSpeedEnchant(session.Rules().depthStrider),
                      .swiftSneak = session.Carried().SwiftSneakEnchant(),
                      .soulSpeed = session.Carried().SoulSpeedEnchant() > 0,
                      .leatherBoots = session.Carried().inventory.armor[3].name == "minecraft:leather_boots",
                  });
        actors.emplace_or_replace<movement::AttachedRockets>(self, session.javaPlayer.AttachedRocketCount());
        state.yaw = javaYaw;
        if (!asleep)
            javaHeadYaw = javaYaw;
    }

    void LocalPlayer::ReadJavaTerrain(java::GameSession& session, const physics::World& world) {
        const auto dimension = session.javaWorld.Dimension1201();
        movement::JavaTerrain terrain{
            .blocks = &world,
            .border = session.javaWorld.Border(),
            .bottomY = dimension.bottom * 16,
            .ultraWarm = dimension.ultraWarm,
        };
        // Interpolation has just advanced for this tick. Use the current Java vehicle boxes, not the
        // Bedrock snapshot of the previous frame.
        if (!session.Spectator())
            session.Entities().SnapshotJavaCollisionBoxes(
                session.Movement().RidingUid(), terrain.obstacles,
                static_cast<java::Version>(session.Connection().Protocol()));
        terrain.addLids(session.NetLevel().ShulkerLids());
        actors.ctx().insert_or_assign(std::move(terrain));
    }

    void LocalPlayer::MoveJavaLids(java::GameSession& session, const physics::World& world) {
        session.TickLids();
        const auto& lids = session.NetLevel().ShulkerLids();
        if (lids.empty())
            return;
        const physics::LidWorld lidded(world, lids);
        ReadJavaTerrain(session, lidded);
        movement::pushByLids(actors, self, *version.systems, lids);
    }

    void LocalPlayer::SendJavaActions(java::GameSession& session) {
        const auto reportFlight = [&](bool flying) {
            if (session.javaPlayer.SendAbilities(flying))
                actors.remove<movement::FlightRequest>(self);
        };
        if (const auto* request = actors.try_get<movement::FlightRequest>(self))
            reportFlight(*request == movement::FlightRequest::Start);
        if (const auto* jump = actors.try_get<movement::HorseJumpRequest>(self))
            session.javaPlayer.SendHorseJump(jump->power);
        if (actors.all_of<movement::GlideRequest>(self))
            session.javaPlayer.SendStartElytra();
        // Landing may follow a flight toggle in the same tick. Send both transitions.
        if (actors.all_of<movement::Landed>(self)) {
            actors.emplace_or_replace<movement::FlightRequest>(self, movement::FlightRequest::Stop);
            reportFlight(false);
        }
        actors.remove<movement::HorseJumpRequest, movement::GlideRequest, movement::Landed>(self);
    }

    void LocalPlayer::SendJavaMove(java::GameSession& session, const std::optional<entity::Entity>& mount,
                                   bool oldSprint, bool oldSneak) {
        const auto& stick = actors.get<movement::StickInput>(self);
        const bool jump = actors.get<movement::JumpInput>(self).held;
        const bool sneak = actors.get<movement::SneakInput>(self).held;
        movement::MoveInput packet;
        packet.javaPosition = std::array<double, 3>{state.x, state.y, state.z};
        packet.position[0] = static_cast<float>(state.x);
        packet.position[1] = static_cast<float>(state.y);
        packet.position[2] = static_cast<float>(state.z);
        packet.yaw = javaYaw;
        packet.pitch = javaPitch;
        packet.onGround = state.onGround;
        packet.moveX = -stick.strafe;
        packet.moveZ = stick.forward;
        packet.javaCollisionPose = {state.collisionHeight, state.fallDistance, sneak,
                                    actors.get<movement::ArmorPerks>(self).leatherBoots};
        packet.eyeHeight = EyeHeight(session);
        packet.delta[0] = static_cast<float>(state.vx);
        packet.delta[1] = static_cast<float>(state.vy);
        packet.delta[2] = static_cast<float>(state.vz);
        packet.hasDelta = true;
        if (const auto* move = actors.try_get<movement::VehicleMove>(self)) {
            [[maybe_unused]] const bool moved =
                session.Entities().PredictJavaVehicle(*mount, move->position, move->velocity, move->yaw,
                                                      move->pitch, move->onGround, move->paddles);
            assert(moved);
            packet.javaVehicle =
                movement::MoveInput::JavaVehiclePose{mount->runtimeId,
                                                     {move->position.x, move->position.y, move->position.z},
                                                     move->yaw,
                                                     move->pitch,
                                                     move->paddles,
                                                     mount->spawnSerial,
                                                     mount->javaVehicleCorrectionSerial};
            actors.remove<movement::VehicleMove>(self);
        }
        if (actors.all_of<movement::JavaVehicle>(self)) {
            // MovementInputFromOptions (sneak scales by 0.3 in double) then the 0.98 decay of
            // EntityLivingBase.onLivingUpdate; vanilla strafe is positive to the left.
            float moveStrafe = -stick.strafe, moveForward = stick.forward;
            if (sneak) {
                moveStrafe = static_cast<float>(static_cast<double>(moveStrafe) * 0.3);
                moveForward = static_cast<float>(static_cast<double>(moveForward) * 0.3);
            }
            packet.javaRiding = true;
            packet.javaStrafe = moveStrafe * 0.98f;
            packet.javaForward = moveForward * 0.98f;
            packet.javaJump = jump;
            packet.javaSneak = sneak;
        }
        const bool sprinting = Sprinting(), sneaking = Sneaking();
        if (sprinting)
            packet.flags.push_back(Flag::Sprinting);
        if (sneaking)
            packet.flags.push_back(Flag::Sneaking);
        if (oldSprint != sprinting)
            packet.flags.push_back(sprinting ? Flag::StartSprinting : Flag::StopSprinting);
        if (oldSneak != sneaking)
            packet.flags.push_back(sneaking ? Flag::StartSneaking : Flag::StopSneaking);
        if (const auto* request = actors.try_get<movement::FlightRequest>(self))
            packet.flags.push_back(*request == movement::FlightRequest::Start ? InputFlag::StartFlying
                                                                              : InputFlag::StopFlying);
        // EntityPlayerSP keeps sending its movement packets while asleep.
        if (session.Actions().SendMove(packet))
            actors.remove<movement::FlightRequest>(self);
    }

    void LocalPlayer::MoveJava(java::GameSession& session, const InputManager& input,
                               const physics::World& world) {
        session.javaPlayer.TickAttackCooldown();
        const bool oldSprint = Sprinting(), oldSneak = Sneaking();
        std::optional<entity::Entity> mount;
        if (const int64_t ridden = session.Movement().RidingUid();
            ridden != 0 && !session.Entities().FindUnique(ridden, mount.emplace()))
            mount.reset();

        state.betaMovement = session.World().betaWorld;
        ReadJavaInput(session, input, mount);
        ReadJavaPlayer(session);
        // The lids move at the end of the tick.
        const auto lids = session.NetLevel().ShulkerLids();
        const physics::LidWorld lidded(world, lids);
        ReadJavaTerrain(session, lids.empty() ? world : lidded);
        ecs::run(version.systems->tick, actors);
        if (session.World().betaWorld) {
            SetSprinting(false);
            actors.remove<movement::Swimming, movement::Crawling, movement::Gliding>(self);
        }
        ecs::run(version.systems->travel, actors);

        if (auto* passenger = actors.try_get<movement::Passenger>(self))
            passenger->seatKnown = actors.all_of<movement::BoatPassenger>(self);
        if (state.yaw != javaYaw) {
            javaYaw = state.yaw;
            javaCameraYaw = javaYaw + 90.0f;
            forcedYaw = javaCameraYaw;
        }
        const auto& speed = actors.get<java::MovementAttribute>(self);
        session.javaPlayer.SetSpeedAttribute(speed);
        SendJavaActions(session);

        const double horizontal = std::hypot(state.x - previous.x, state.z - previous.z),
                     vertical = state.y - previous.y;
        walkBob.Tick(horizontal, std::hypot(state.vx, state.vz), state.onGround && !Flying(), false, vertical,
                     Sneaking());
        tickTravelDistance = std::hypot(horizontal, vertical);
        travelDistance += tickTravelDistance;
        ++tickCounter;
        const int bowTicks = fovBow ? static_cast<int>(std::min<uint64_t>(
                                          tickCounter >= itemUseStart ? tickCounter - itemUseStart : 0, 20))
                                    : -1;
        fov.Tick(JavaMovementFovTarget(speed.Speed(), session.Player().WalkSpeed(), Flying(), bowTicks, false,
                                       fovEffectsEnabled ? 1.0f : 0.0f));
        SendJavaMove(session, mount, oldSprint, oldSneak);

        actors.ctx().insert_or_assign(movement::MovingBlocks{session.NetLevel().AdvanceJavaPistons()});
        ecs::run(version.systems->afterMove, actors);
        MoveJavaLids(session, world);

        if (tickObserver) {
            const auto& stick = actors.get<movement::StickInput>(self);
            tickObserver({.tick = session.Movement().LastAuthTick(),
                          .state = state,
                          .forward = stick.forward,
                          .strafe = stick.strafe,
                          .jump = actors.get<movement::JumpInput>(self).held,
                          .sneak = Sneaking(),
                          .sprint = Sprinting()});
        }
    }

    void LocalPlayer::TickJava(GameSession& joined, const InputManager& input, const Camera& camera,
                               const physics::World& world, const BeforeTick& beforeTick) {
        auto& session = java::Of(joined);
        session.Cooldowns().running.Tick();
        // Minecraft.runTick: the controller syncs the held item, received packets are applied
        // (the server's sprint flag), then key bindings, clicks and the held-block controller
        // run before the player entity's update sends its movement packets.
        session.javaPlayer.BeginTick();
        if (const auto sprintState = session.javaPlayer.TakeSprintState())
            SetSprinting(*sprintState);
        if (beforeTick)
            beforeTick();
        previous = state;
        forcedYaw.reset();
        forcedPitch.reset();
        SyncJavaRotation(camera);

        switch (session.Rules().presence) {
        case PlayerPresence::Always:
            MoveJava(session, input, world);
            break;
        case PlayerPresence::Listed:
            if (session.javaPlayer.BeginEntityTick())
                MoveJava(session, input, world);
            session.javaPlayer.EndEntityTick(state.x, state.y, state.z);
            break;
        case PlayerPresence::LoadedChunk:
            if (world.CollisionColumnPresent(static_cast<int>(std::floor(state.x)),
                                             static_cast<int>(std::floor(state.z))))
                MoveJava(session, input, world);
            break;
        }
    }
}
