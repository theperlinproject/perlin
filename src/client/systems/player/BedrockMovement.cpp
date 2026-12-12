#include "client/systems/player/MovementState.hpp"
#include "client/systems/player/LocalPlayer.hpp"

#include "client/systems/blocks/BlockCollision.hpp"
#include "world/movement/PerlinPowderSnow.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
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
    namespace {
        float BedrockYaw(float cameraYaw) {
            float yaw = std::fmod(cameraYaw - 90.0f, 360.0f);
            if (yaw >= 180.0f)
                yaw -= 360.0f;
            if (yaw < -180.0f)
                yaw += 360.0f;
            return yaw;
        }

    }
    void LocalPlayer::Tick(GameSession& session, const InputManager& input, const Camera& cameraIn,
                           const physics::World& world, const BeforeTick& beforeTick) {
        if (session.IsJava()) {
            TickJava(session, input, cameraIn, world, beforeTick);
            return;
        }
        session.TickItemCooldowns();
        const bool asleep = session.Player().Sleeping();
        const int dimension = session.World().DimensionId();
        const bool dimensionChanged = replayDimension && *replayDimension != dimension;
        replayDimension = dimension;
        const bool dimensionChanging = session.World().DimensionChanging();
        const bool savePrediction = !asleep && !rideLock && !dimensionChanged && !dimensionChanging;
        if (!savePrediction)
            history.clear();
        ApplyAttributeUpdates(session);
        Camera camera = cameraIn;
        forcedYaw.reset();
        forcedPitch.reset();
        if (std::exchange(resetControlPitch, false)) {
            camera.pitch = 0.0f;
            forcedPitch = camera.pitch;
        }
        const uint64_t nextTick = session.Movement().LastAuthTick() + 1;
        std::optional<GameSession::ServerMotion> tickTeleport;
        for (auto it = futureTeleports.begin(); it != futureTeleports.end();) {
            if (it->tick < nextTick) {
                tickTeleport = *it;
                it = futureTeleports.erase(it);
            } else {
                ++it;
            }
        }
        ApplyTeleport(state, tickTeleport);
        if (tickTeleport) {
            ++teleportSerial;
            tickTravelDistance = 0.0;
        }
        if (beforeTick)
            beforeTick();
        previous = state;
        const physics::State before = state;
        const auto effects = session.GetEffects();
        const bool currentWater = physics::TouchingWater(state, world);
        const bool itemSlow =
            this->itemSlow && input.IsDown(Action::Use) && (!itemSlowUntil || tickCounter < itemSlowUntil);

        const float forward = asleep ? 0.0f : input.Axis(Action::Forward, Action::Back);
        const float strafe = asleep ? 0.0f : input.Axis(Action::Right, Action::Left);
        const bool jump = !asleep && input.IsDown(Action::Jump);
        const bool sneakHeldKey = input.IsDown(Action::Sneak);
        const bool sneakKey = sneakToggle ? sneakLatch : sneakHeldKey;
        if (rideLock && sneakKey && !sneakHeld && !(session.Player().InputLocks() & 256u))
            session.Actions().SendLeaveVehicle();
        const bool sprintHeldKey = input.IsDown(Action::Sprint);
        const bool sprintKey =
            sprintToggle ? (sprintLatch || input.InjectedDown(Action::Sprint)) : sprintHeldKey;

        const bool wasSprinting = sprinting;

        const bool sneakScaled = (sneakKey || sneaking) && !flying && !swimming;
        physics::MoveVector move =
            physics::ProcessMoveInput(forward, strafe, sneakScaled, currentWater, 1.0f, sneakSpeed);
        // CameraInputTransformSystem follows normalized/sneak-scaled input and precedes
        // ItemUseSlowdownApplySystem in the matched 1.26.51 client.
        const float moveLength = std::sqrt(move.forward * move.forward + move.strafe * move.strafe);
        if (!asleep && !rideLock && moveLength > std::numeric_limits<float>::epsilon()) {
            if (cameraScheme == 1) {
                const float cy = glm::radians(cameraControlYaw);
                const float wx = move.forward * std::cos(cy) - move.strafe * std::sin(cy);
                const float wz = move.forward * std::sin(cy) + move.strafe * std::cos(cy);
                camera.yaw = glm::degrees(std::atan2(wz, wx));
                forcedYaw = camera.yaw;
                camera.pitch = 0.0f;
                forcedPitch = camera.pitch;
                move.forward = moveLength;
                move.strafe = 0.0f;
            } else if (cameraScheme == 2) {
                camera.pitch = 0.0f;
                forcedPitch = camera.pitch;
                const float coordinate = physics::bds::detail::Round(
                    physics::bds::detail::Round((cameraControlYaw - camera.yaw) * 0.017453292f) * 10430.378f);
                const float sine = physics::bds::CurrentSineEntry(physics::bds::SineIndex(coordinate));
                const float cosine = physics::bds::CurrentSineEntry(
                    physics::bds::SineIndex(physics::bds::detail::Round(coordinate + 16384.0f)));
                const float relativeForward = move.forward * cosine - move.strafe * sine;
                move.strafe = move.strafe * cosine + move.forward * sine;
                move.forward = relativeForward;
            } else if (cameraScheme == 3) {
                if (moveLength <= 0.1f) {
                    move = {};
                } else {
                    camera.pitch = 0.0f;
                    forcedPitch = camera.pitch;
                    const float fromForward = 1.0f - move.forward;
                    const float turn = move.forward < 0.0f ? 2.0f - fromForward : fromForward;
                    if (turn > 0.23f) {
                        const float shifted = turn - 1.0f;
                        const float amount = (1.0f + shifted * shifted * shifted) * 10.0f;
                        camera.yaw += move.strafe > 0.0f ? amount : -amount;
                        forcedYaw = camera.yaw;
                    }
                    if (turn > 0.66f)
                        move = {};
                }
            }
        }
        if (itemSlow) {
            const float useScale = itemSlowModifier * itemSlowModifier;
            move.forward *= useScale;
            move.strafe *= useScale;
        }

        sneakSpeed = physics::SneakSpeed(session.SwiftSneakEnchant(), sneaking);

        const GameSession::Vitals vitals = session.GetVitals();
        tooHungryToSprint = vitals.known && vitals.hunger <= 6.0f && !session.Player().MayFly();
        bool blind = false;
        for (const auto& effect : effects)
            if (effect.id == 15)
                blind = true;

        if (itemSlow) {
            sprintTapTicks = 0;
            // Starting use must end an existing sprint as well as prevent
            // a new one. Retain the toggle latch so sprint can resume on release.
            sprinting = false;
        }
        if (sprintTapTicks > 0)
            --sprintTapTicks;

        constexpr float kSprintAxis = 0.70710677f;
        bool sprintIntent = sprinting, sprintStarted = false, moveStop = false;
        if (!itemSlow && move.forward >= kSprintAxis && !tooHungryToSprint && !sprinting && !blind) {
            if (sprintKey) {
                sprintStarted = true;
            } else if ((currentWater || state.onGround || flying) && !prevSneakInput && !prevForwardHigh) {

                if (sprintTapTicks > 0)
                    sprintStarted = true;
                else
                    sprintTapTicks = 7;
            }
            sprintIntent = sprintStarted;
        }
        if (sprintIntent) {
            moveStop = true;

            const float forwardSq = move.forward * move.forward;
            const float strafeSq = move.strafe * move.strafe;
            const float length = std::sqrt(forwardSq + strafeSq);
            if (move.forward > 0.0f && length >= kSprintAxis && std::fabs(move.strafe) <= kSprintAxis) {

                const float requestX = std::fabs(state.requestX), requestZ = std::fabs(state.requestZ);
                const bool stuckZ = requestZ > requestX &&
                                    std::fabs(static_cast<float>(state.z) - state.requestFromZ) < 0.00005f;
                const bool stuckX = requestX > requestZ &&
                                    std::fabs(static_cast<float>(state.x) - state.requestFromX) < 0.00005f;
                moveStop = stuckZ || stuckX;
            }
            bool stop;
            if (swimming)
                stop = !currentWater;
            else if (currentWater && jumpHeld)
                stop = true;
            else
                stop = moveStop || tooHungryToSprint;

            if (stop)
                sprinting = false;
            else if (sprintStarted)
                sprinting = true;
        }

        if (flyTapTicks > 0)
            --flyTapTicks;

        const bool flyingTravel = flying;
        if (session.Player().MayFly() && !session.NoClip() && !session.Spectator() && !rideLock && jump &&
            !jumpHeld) {
            if (flyTapTicks > 0) {
                flying = !flying;
                (flying ? sendStartFlying : sendStopFlying) = true;
                flyPending = true;
                flyPendingAt = std::chrono::steady_clock::now();
                flyTapTicks = 0;
            } else {
                flyTapTicks = 7;
            }
        }

        const bool wasSneaking = sneaking;
        const auto headInWaterAt = [&](float eyeHeight) {
            const int x = static_cast<int>(std::floor(state.x)), z = static_cast<int>(std::floor(state.z));
            const float eyeY = static_cast<float>(state.y) + eyeHeight;
            const int y = static_cast<int>(std::floor(eyeY));
            const auto cell = world.Query(x, y, z);
            if (cell.fluid != 1)
                return false;

            const int depth = cell.fluidDepth < 8 ? cell.fluidDepth + 1 : 1;
            const float drop = static_cast<float>(depth) / 9.0f + std::bit_cast<float>(0xbde38e39u);
            const float height = static_cast<float>(y + 1) - drop;
            return height > eyeY;
        };
        const bool headInWaterBeforePose =
            headInWaterAt(static_cast<float>((swimming || crawling || gliding) ? physics::kCrawlEye
                                             : sneaking                        ? physics::kSneakEye
                                                                               : physics::kStandEye));
        bool forcedSneak = false;
        bool wantCrawl = false;

        if (!flying && !rideLock && !gliding && !swimming && !state.spinAttack) {
            if (!physics::PoseFits(state, world, physics::kStandHeight)) {
                if (physics::PoseFits(state, world, physics::kSneakHeight))
                    forcedSneak = true;

                else if (physics::PoseFits(state, world, physics::kCrawlHeight)) {
                    wantCrawl = !state.inWater;
                    swimming = state.inWater;
                } else
                    wantCrawl = crawling || state.crawling;
            }
        }
        crawling = wantCrawl;
        sneaking = (sneakKey || forcedSneak) && !flying;
        if (crawling) {
            sprinting = false;
            sneaking = true;
        }

        const bool column = session.ColumnSettled(static_cast<int>(std::floor(state.x)) >> 4,
                                                  static_cast<int>(std::floor(state.z)) >> 4);
        const bool simulate = column && !asleep && !dimensionChanging;

        const auto swimBox = physics::BoundingBox(state, wasSneaking);

        const auto boxCentre = [](double lo, double hi) {
            const float half = (static_cast<float>(hi) - static_cast<float>(lo)) * 0.5f;
            return static_cast<int>(std::floor(half + static_cast<float>(lo)));
        };
        const auto aboveSwimBox =
            world.Query(boxCentre(swimBox.x0, swimBox.x1), boxCentre(swimBox.y0, swimBox.y1) + 1,
                        boxCentre(swimBox.z0, swimBox.z1));
        const float lookPitch =
            physics::bds::InterpolateAngle(state.previousRotation.pitch, BedrockPitch(camera.pitch), 1.0f);
        const float lookCoordinate =
            physics::bds::detail::Round(physics::bds::detail::Round(lookPitch * -0.017453292f) * 10430.378f);
        const float lookY = physics::bds::CurrentSineEntry(physics::bds::SineIndex(lookCoordinate));
        const bool canStartSwimUp =
            lookY < 0.15f || !aboveSwimBox.isAir || aboveSwimBox.fluid != 0 || !aboveSwimBox.Empty();

        if (!swimming) {
            if (!flying && headInWaterBeforePose && canStartSwimUp && sprintIntent && !moveStop)
                swimming = true;
        } else if (physics::PoseFits(state, world, physics::kStandHeight)) {
            const float forwardSq = move.forward * move.forward;
            const float strafeSq = move.strafe * move.strafe;
            const float length = std::sqrt(forwardSq + strafeSq);
            if (length < kSprintAxis || tooHungryToSprint || rideLock || !currentWater)
                swimming = false;
        }

        if (swimming && !physics::PoseFits(state, world, physics::kStandHeight)) {
            const float moveSq = forward * forward + strafe * strafe;
            const bool sneakGap = physics::PoseFits(state, world, physics::kSneakHeight);
            const bool leaveSwim =
                sneakGap ? moveSq < 0.49999997f
                         : physics::PoseFits(state, world, physics::kCrawlHeight) && !state.inWater;
            if (leaveSwim) {
                swimming = false;
                sprinting = false;
                sneaking = true;
                if (sneakGap)
                    forcedSneak = true;
                else
                    crawling = true;
            }
        }

        if (!gliding && hasElytra && jump && !jumpHeld && !state.onGround && !flying && !rideLock)
            gliding = true;

        if (gliding) {
            const auto glideFlags = session.Player().ActorFlags();
            const auto glideFeet = world.Query(static_cast<int>(std::floor(state.x)),
                                               static_cast<int>(std::floor(static_cast<float>(state.y))),
                                               static_cast<int>(std::floor(state.z)));
            const auto glideBoots = session.GetArmorItem(3);
            const bool leatherBoots = !glideBoots.Empty() && (glideBoots.name == "minecraft:leather_boots" ||
                                                              glideBoots.name == "leather_boots");
            const bool climbing = (glideFlags[0] & proto::FlagsMetadataFlags1::Wallclimbing) != 0 ||
                                  ((glideFlags[0] & proto::FlagsMetadataFlags1::CanClimb) != 0 &&
                                   (glideFeet.climbable || (glideFeet.powderSnow && leatherBoots)));
            if (!hasElytra || state.onGround || state.inWater || flying || rideLock || climbing ||
                (jump && !jumpHeld && !session.Player().Instabuild() && fallFlyTicks > 10))
                gliding = false;
        }
        {
            const auto glideNow = std::chrono::steady_clock::now();
            const bool serverGlide = session.Player().ServerGliding();
            if (serverGlide)
                glideReported = true;
            if (gliding != glideLocal) {
                glideLocal = gliding;
                glideChangedAt = glideNow;
            }
            if (glideReported && glideNow - glideChangedAt > std::chrono::milliseconds(600)) {
                if (gliding && !serverGlide) {
                    gliding = false;
                    glideLocal = false;
                    glideChangedAt = glideNow;
                } else if (!gliding && serverGlide && hasElytra && !state.onGround && !state.inWater &&
                           !flying && !rideLock) {
                    gliding = true;
                    glideLocal = true;
                    glideChangedAt = glideNow;
                }
            }
        }

        const bool glideLift = gliding && jump && session.Player().Instabuild() && fallFlyTicks >= 11;
        fallFlyTicks = gliding ? fallFlyTicks + 1 : 0;
        physics::Input in;
        in.immobile = session.Player().IsImmobile();
        in.gliding = gliding;
        in.glideLift = glideLift;
        in.crawl = crawling;
        in.forceCrouch = forcedSneak;
        if (pendingRiptide > 0 && simulate)
            in.riptideLevel = pendingRiptide;
        if (in.riptideLevel > 0 || state.spinAttack)
            in.mobBoxes = mobBoxes;
        pendingRiptide = 0;
        in.pitch = BedrockPitch(camera.pitch);
        in.swimming = swimming && !gliding;
        in.headInWater =
            headInWaterAt(static_cast<float>((swimming || crawling || gliding) ? physics::kCrawlEye
                                             : sneaking                        ? physics::kSneakEye
                                                                               : physics::kStandEye));
        in.lookY = lookY;
        in.forward = move.forward;
        in.strafe = move.strafe;
        in.jump = jump;
        in.sneak = sneakKey;
        in.sprint = sprinting;
        in.flying = flying;
        in.flyToggled = flying != flyingTravel;
        in.flyUp = flying && jump;
        in.flyDown = flying && sneakKey;
        in.noClip = flying && (session.NoClip() || session.Spectator());
        in.creativeFlight = session.GameType() == 1 ||
                            (session.GameType() == 5 && session.World().Settings().worldGameMode == 1);
        const auto actorFlags = session.Player().ActorFlags();
        in.canClimb = (actorFlags[0] & proto::FlagsMetadataFlags1::CanClimb) != 0;
        in.wallClimbing = (actorFlags[0] & proto::FlagsMetadataFlags1::Wallclimbing) != 0;
        in.actorMovementFlags = static_cast<uint8_t>(actorFlags[0]);
        in.pushTowardsClosestSpace =
            (actorFlags[1] & proto::FlagsMetadataFlags2::PushTowardsClosestSpace) != 0;
        in.gravity.hasGravity = (actorFlags[0] & proto::FlagsMetadataFlags1::AffectedByGravity) != 0;
        in.gravity.inScaffolding = (actorFlags[1] & proto::FlagsMetadataFlags2::InScaffolding) != 0;
        in.gravity.overScaffolding = (actorFlags[1] & proto::FlagsMetadataFlags2::OverScaffolding) != 0;
        in.gravity.descendThroughBlock =
            (actorFlags[1] & proto::FlagsMetadataFlags2::FallThroughScaffolding) != 0;
        const auto boots = session.GetArmorItem(3);
        in.canStandOnPowderSnow =
            !boots.Empty() && (boots.name == "minecraft:leather_boots" || boots.name == "leather_boots");
        const auto contactBox = physics::BoundingBox(state, wasSneaking);
        const auto scaffold = physics::bds::SenseScaffolding(
            physics::bds::CollisionBox{static_cast<float>(contactBox.x0), static_cast<float>(contactBox.y0),
                                       static_cast<float>(contactBox.z0), static_cast<float>(contactBox.x1),
                                       static_cast<float>(contactBox.y1), static_cast<float>(contactBox.z1)},
            [&](int32_t x, int32_t y, int32_t z) {
                return world.ClimberCell(x, y, z);
            },
            in.canStandOnPowderSnow);
        in.gravity.inScaffolding = scaffold.inside;
        in.gravity.overScaffolding = scaffold.over;
        in.inAscendableBlock = scaffold.ascendable;
        in.overDescendableBlock = scaffold.descendable;
        in.gravity.descendThroughBlock = in.sneak && in.overDescendableBlock;

        bool leatherArmor = false;
        const auto armor = session.GetArmor();
        for (const auto& piece : armor) {
            std::string_view name = piece.name;
            if (name.starts_with("minecraft:"))
                name.remove_prefix(10);
            leatherArmor |= !piece.Empty() && (name == "leather_helmet" || name == "leather_chestplate" ||
                                               name == "leather_leggings" || name == "leather_boots");
        }
        const bool spectatorMode = session.GameType() == 6 ||
                                   (session.GameType() == 5 && session.World().Settings().worldGameMode == 6);

        physics::Attributes attributes;
        GameSession::MovementAttributeState movementAttribute;
        attributes.speed =
            session.PredictedMovementSpeed(sprinting, freezeStrength, movementAttribute, effects);
        attributes.flySpeed = session.Player().FlySpeed();
        attributes.verticalFlySpeed = session.Player().VFlySpeed();
        attributes.airDrag = session.Player().AirDragAttribute();
        attributes.waterWalkSpeedEnchant = session.WaterWalkSpeedEnchant();
        attributes.soulSpeed = session.SoulSpeedEnchant() > 0;
        attributes.underwaterSpeed = session.Player().UnderwaterMovementSpeedAttribute();
        attributes.lavaSpeed = session.Player().LavaMovementSpeedAttribute();
        for (const auto& effect : effects) {
            if (effect.id == 8)
                attributes.jumpBoost = effect.amplifier + 1;
            else if (effect.id == 24)
                attributes.levitation = effect.amplifier + 1;
            else if (effect.id == 27)
                attributes.slowFalling = true;
            else if (effect.id == 33)
                attributes.weaving = true;
        }

        if (predictGlideBoost && simulate)
            in.movementEffects.push_back(
                {nextTick, 20, static_cast<int32_t>(physics::bds::MovementEffectType::GlideBoost)});
        predictGlideBoost = false;
        if (simulate) {
            in.movementEffects.insert(in.movementEffects.end(), futureMovementEffects.begin(),
                                      futureMovementEffects.end());
            futureMovementEffects.clear();
        }

        state.yaw = BedrockYaw(camera.yaw);
        Record rec;
        rec.input = in;
        rec.attributes = attributes;
        rec.movementAttribute = std::move(movementAttribute);
        rec.attributePresence = session.Player().MovementAttributePresence();
        const size_t recordedAttributeCount = futureAttributeUpdates.size();
        rec.attributeUpdates = futureAttributeUpdates;
        rec.effects = effects;
        const size_t recordedEffectCount = futureEffectUpdates.size();
        for (const auto& update : futureEffectUpdates)
            rec.effectUpdates.push_back(AgeEffectUpdate(update, nextTick - 1));
        rec.yaw = state.yaw;
        rec.before = state;
        rec.simulated = simulate;
        rec.freeze = freezeStrength;
        rec.teleport = tickTeleport;

        for (const auto& pending : futureMotion) {
            rec.motion = pending.velocity;
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("move", "motion_apply stamp={} target={}", pending.tick, nextTick);
        }
        futureMotion.clear();
        ApplyMotion(state, rec.motion);
        bool groundJumpStarted = false;
        if (simulate) {
            groundJumpStarted = physics::Step(state, in, attributes, world);
        } else {
            state.vx = state.vy = state.vz = 0;
        }

        const bool drivingVehicle = TickVehicle(session, forward, strafe, jump, in.pitch, world);
        if (rideLock) {
            state.x = rideX;
            state.y = rideY;
            state.z = rideZ;
            state.vx = state.vy = state.vz = 0;
            state.onGround = true;
            flying = false;
        }
        const auto frozenBox =
            physics::BoundingBox(state, state.collisionHeight == static_cast<float>(physics::kSneakHeight));
        rec.freezeRising =
            !leatherArmor && !spectatorMode &&
            physics::bds::TouchesPowderSnow(
                static_cast<float>(frozenBox.x0), static_cast<float>(frozenBox.y0),
                static_cast<float>(frozenBox.z0), static_cast<float>(frozenBox.x1),
                static_cast<float>(frozenBox.y1), static_cast<float>(frozenBox.z1), [&](int x, int y, int z) {
                    return world.Query(x, y, z).powderSnow;
                });
        freezeStrength = physics::bds::FreezeStep(freezeStrength, rec.freezeRising);
        const double horizontalTravel = std::hypot(state.x - before.x, state.z - before.z);
        const double verticalTravel = state.y - before.y;
        walkBob.Tick(horizontalTravel, state.onGround && !flying, state.inWater && sprinting, verticalTravel,
                     sneaking);
        // Measure the simulated step, excluding teleports and prediction corrections.
        tickTravelDistance = std::hypot(horizontalTravel, verticalTravel);
        travelDistance += tickTravelDistance;
        ++tickCounter;

        const int bowTicks = fovBow ? static_cast<int>(std::min<uint64_t>(
                                          tickCounter >= itemUseStart ? tickCounter - itemUseStart : 0, 20))
                                    : -1;
        fov.Tick(JavaMovementFovTarget(attributes.speed, session.Player().WalkSpeed(), flying, bowTicks,
                                       fovScope && cameraIn.mode == PerspectiveMode::FirstPerson,
                                       fovEffectsEnabled ? 1.0f : 0.0f));

        GameSession::MoveInput packet;
        std::vector<uint32_t>& f = packet.flags;
        const bool goLeft = strafe < 0.0f, goRight = strafe > 0.0f;
        const bool goForward = forward > 0.0f, goBack = forward < 0.0f;
        if (goForward)
            f.push_back(InputFlag::Up);
        if (goBack)
            f.push_back(InputFlag::Down);
        if (goLeft)
            f.push_back(InputFlag::Left);
        if (goRight)
            f.push_back(InputFlag::Right);
        if (goForward && goLeft)
            f.push_back(Flag::UpLeft);
        if (goForward && goRight)
            f.push_back(Flag::UpRight);
        if (goBack && goLeft)
            f.push_back(Flag::DownLeft);
        if (goBack && goRight)
            f.push_back(Flag::DownRight);

        const bool jumpInitiated =
            !flying && (groundJumpStarted || (before.jumpDelay == 0 && state.jumpDelay == 9));
        if (jump) {
            f.push_back(Flag::JumpDown);
            f.push_back(Flag::Jumping);
            f.push_back(Flag::JumpCurrentRaw);
            f.push_back(Flag::WantUp);
        }
        if (jumpInitiated)
            f.push_back(Flag::StartJumping);
        if (jump && !jumpHeld)
            f.push_back(Flag::JumpPressedRaw);
        if (!jump && jumpHeld)
            f.push_back(Flag::JumpReleasedRaw);
        jumpHeld = jump;

        prevSneakInput = sneakKey;
        prevForwardHigh = move.forward >= kSprintAxis;

        if (sneakKey) {
            f.push_back(Flag::Sneaking);
            f.push_back(Flag::SneakDown);
            f.push_back(Flag::SneakCurrentRaw);
            f.push_back(Flag::WantDown);
        }
        if (sneaking && !wasSneaking)
            f.push_back(Flag::StartSneaking);
        if (!sneaking && wasSneaking)
            f.push_back(Flag::StopSneaking);
        if (sneakKey && !sneakHeld)
            f.push_back(Flag::SneakPressedRaw);
        if (!sneakKey && sneakHeld)
            f.push_back(Flag::SneakReleasedRaw);
        sneakHeld = sneakKey;

        if (sprintKey)
            f.push_back(Flag::SprintDown);
        if (sprinting)
            f.push_back(Flag::Sprinting);
        if (sprinting && !wasSprinting)
            f.push_back(Flag::StartSprinting);
        if (!sprinting && wasSprinting)
            f.push_back(Flag::StopSprinting);
        sprintHeld = sprintKey;
        if (swimming && !sentSwimming)
            f.push_back(Flag::StartSwimming);
        if (!swimming && sentSwimming)
            f.push_back(Flag::StopSwimming);
        sentSwimming = swimming;
        if (crawling && !sentCrawling)
            f.push_back(Flag::StartCrawling);
        if (!crawling && sentCrawling)
            f.push_back(Flag::StopCrawling);
        sentCrawling = crawling;
        if (gliding && !sentGliding)
            f.push_back(Flag::StartGliding);
        if (!gliding && sentGliding)
            f.push_back(Flag::StopGliding);
        if (in.riptideLevel > 0)
            f.push_back(Flag::StartSpinAttack);
        if ((before.spinAttack || in.riptideLevel > 0) && !state.spinAttack)
            f.push_back(Flag::StopSpinAttack);
        sentGliding = gliding;

        if (flying && jump)
            f.push_back(Flag::Ascend);
        if (flying && sneakKey)
            f.push_back(Flag::Descend);
        if (sendStartFlying) {
            f.push_back(InputFlag::StartFlying);
            sendStartFlying = false;
        }
        if (sendStopFlying) {
            f.push_back(InputFlag::StopFlying);
            sendStopFlying = false;
        }
        if (state.horizontalCollision)
            f.push_back(Flag::HorizontalCollision);
        if (state.verticalCollision)
            f.push_back(Flag::VerticalCollision);

        packet.moveX = -move.strafe;
        packet.moveZ = move.forward;
        packet.rawX = asleep ? 0.0f : -input.AxisBeforeServerLocks(Action::Right, Action::Left);
        packet.rawZ = asleep ? 0.0f : input.AxisBeforeServerLocks(Action::Forward, Action::Back);
        const MoveAxes analog = asleep ? MoveAxes{} : input.AnalogMovement();
        packet.analogX = -analog.strafe;
        packet.analogZ = analog.forward;
        packet.device = input.Device();
        packet.interaction = input.Interaction();
        packet.yaw = BedrockYaw(camera.yaw);
        packet.pitch = BedrockPitch(camera.pitch);
        packet.cameraOrientation = cameraView;
        packet.eyeHeight = kPlayerEyeHeight;
        packet.position[0] = static_cast<float>(state.x);
        packet.position[1] = static_cast<float>(state.y);
        packet.position[2] = static_cast<float>(state.z);
        packet.delta[0] = static_cast<float>(state.vx);
        packet.delta[1] = static_cast<float>(state.vy);
        packet.delta[2] = static_cast<float>(state.vz);
        packet.hasDelta = true;
        packet.onGround = state.onGround;

        session.SetPose(packet.position[0], packet.position[1], packet.position[2], packet.yaw, packet.pitch);
        if (drivingVehicle && boatActive) {

            packet.eyeHeight = 0.0f;
            packet.position[0] = boat.x;
            packet.position[1] = boat.y;
            packet.position[2] = boat.z;
            packet.delta[0] = boat.vx;
            packet.delta[1] = boat.vy;
            packet.delta[2] = boat.vz;
            packet.vehicleRotation = std::array<float, 2>{boat.pitch, boat.yaw};
            packet.predictedVehicle = boatUid;
        } else if (drivingVehicle && horseActive) {
            const auto& h = horse.state;
            packet.eyeHeight = 0.0f;
            packet.position[0] = static_cast<float>(h.x);
            packet.position[1] = static_cast<float>(h.y);
            packet.position[2] = static_cast<float>(h.z);
            packet.delta[0] = static_cast<float>(h.vx);
            packet.delta[1] = static_cast<float>(h.vy);
            packet.delta[2] = static_cast<float>(h.vz);
            packet.vehicleRotation = std::array<float, 2>{horse.pitch, horse.yaw};
            packet.predictedVehicle = horseUid;
        }
        if (session.Actions().SendMove(packet)) {
            futureAttributeUpdates.erase(futureAttributeUpdates.begin(),
                                         futureAttributeUpdates.begin() +
                                             std::min(recordedAttributeCount, futureAttributeUpdates.size()));
            futureEffectUpdates.erase(futureEffectUpdates.begin(),
                                      futureEffectUpdates.begin() +
                                          std::min(recordedEffectCount, futureEffectUpdates.size()));
            if (drivingVehicle && boatActive && !boatHistory.empty())
                boatHistory.back().tick = session.Movement().LastAuthTick();
            if (drivingVehicle && horseActive && !horseHistory.empty())
                horseHistory.back().tick = session.Movement().LastAuthTick();
            rec.tick = session.Movement().LastAuthTick();
            rec.after = state;
            if (tickObserver)
                tickObserver(rec.tick, state, rec.input);
            if (savePrediction)
                history.push_back(rec);
            while (history.size() > 200)
                history.pop_front();
        }
    }

}
