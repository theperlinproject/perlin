#include "client/systems/player/component/bedrock/ForcedSneak.hpp"
#include "client/systems/mods/PresentationOverrides.hpp"
#include "client/systems/player/MovementState.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/player/InteractRotation.hpp"
#include "client/systems/player/ArmorFlight.hpp"
#include "client/systems/player/component/shared/ArmorFlyEnabled.hpp"
#include "client/systems/player/component/shared/Blind.hpp"
#include "client/systems/player/component/bedrock/CrawlRequest.hpp"
#include "client/systems/player/component/shared/FlightRequest.hpp"
#include "client/systems/player/component/shared/FlightToggleEnabled.hpp"
#include "client/systems/player/component/bedrock/FreezeImmune.hpp"
#include "client/systems/player/component/shared/GlideRequest.hpp"
#include "client/systems/player/component/shared/Hungry.hpp"
#include "client/systems/player/component/bedrock/Instabuild.hpp"
#include "client/systems/player/component/bedrock/ItemUseSlowdown.hpp"
#include "client/systems/player/component/bedrock/JumpStarted.hpp"
#include "client/systems/player/component/shared/Passenger.hpp"
#include "client/systems/player/component/bedrock/Simulated.hpp"
#include "client/systems/player/component/bedrock/SneakRequest.hpp"
#include "client/systems/player/component/bedrock/SprintRequest.hpp"
#include "client/systems/player/component/bedrock/SwimRequest.hpp"
#include "client/systems/player/component/bedrock/ClimbAbility.hpp"
#include "client/systems/player/component/bedrock/Creative.hpp"
#include "client/systems/player/component/bedrock/FlySpeed.hpp"
#include "client/systems/player/component/bedrock/HeadInWater.hpp"
#include "client/systems/player/component/bedrock/MovementScale.hpp"
#include "client/systems/player/component/bedrock/IgnoresInsideBlocks.hpp"
#include "client/systems/player/component/bedrock/NoClip.hpp"
#include "client/systems/player/component/bedrock/SeeksSpace.hpp"
#include "client/systems/player/component/bedrock/SpinAttack.hpp"
#include "client/systems/player/component/bedrock/StartingEffects.hpp"
#include "client/systems/player/component/bedrock/Tempted.hpp"
#include "client/systems/player/component/bedrock/WasFlying.hpp"
#include "client/systems/player/component/bedrock/Weightless.hpp"
#include "client/systems/player/component/bedrock/Teleported.hpp"
#include "client/systems/player/component/shared/Immobile.hpp"
#include "client/systems/player/component/shared/Spectator.hpp"
#include "client/systems/player/component/shared/StatusEffects.hpp"
#include "client/systems/player/component/shared/Terrain.hpp"
#include "client/systems/player/component/bedrock/TouchInput.hpp"
#include "client/systems/player/correction/EffectCorrection.hpp"
#include "client/systems/player/correction/Replay.hpp"
#include "client/systems/player/system/shared/MovementSystems.hpp"
#include "client/systems/player/DrivenVehicle.hpp"
#include "world/item/Items.hpp"
#include "world/movement/LidWorld.hpp"

#include "protocol/Packets.hpp"
#include "network/bedrock/PlayerConstants.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"
#include "util/SystemInfo.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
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

        bool PlaysAs(GameSession& session, int gameMode) {
            return session.GameType() == gameMode ||
                   (session.GameType() == 5 && session.World().Settings().worldGameMode == gameMode);
        }

        std::string_view ItemName(const session::ItemStackInfo& item) {
            std::string_view name = item.Empty() ? std::string_view{} : item.name;
            if (name.starts_with("minecraft:"))
                name.remove_prefix(10);
            return name;
        }

        bool WearsLeather(GameSession& session) {
            for (const auto& piece : session.Carried().inventory.armor) {
                const std::string_view name = ItemName(piece);
                if (name == "leather_helmet" || name == "leather_chestplate" || name == "leather_leggings" ||
                    name == "leather_boots")
                    return true;
            }
            return false;
        }

        physics::Attributes ServerAttributes(GameSession& session) {
            physics::Attributes attributes;
            attributes.airDrag = session.Player().AirDragAttribute();
            attributes.waterWalkSpeedEnchant =
                session.Carried().WaterWalkSpeedEnchant(session.Rules().depthStrider);
            attributes.soulSpeed = session.Carried().SoulSpeedEnchant() > 0;
            attributes.underwaterSpeed = session.Player().UnderwaterMovementSpeedAttribute();
            attributes.lavaSpeed = session.Player().LavaMovementSpeedAttribute();
            return attributes;
        }

        movement::StatusEffects MovementStatus(const std::vector<session::EffectState>& effects) {
            movement::StatusEffects status;
            for (const auto& effect : effects) {
                if (effect.id == 8)
                    status.jumpBoost = effect.amplifier + 1;
                else if (effect.id == 24)
                    status.levitation = effect.amplifier + 1;
                else if (effect.id == 27)
                    status.slowFalling = true;
                else if (effect.id == 33)
                    status.weaving = true;
            }
            return status;
        }

        // What the player did this tick, in the order the server has always received it.
        class MoveReport {
        public:
            MoveReport(const entt::registry& actors, entt::entity self) : actors(actors), self(self) {}

            std::vector<uint32_t> Flags() {
                const auto& stick = actors.get<movement::StickInput>(self);
                const bool left = stick.strafe < 0.0f, right = stick.strafe > 0.0f;
                const bool forward = stick.forward > 0.0f, back = stick.forward < 0.0f;
                Add(forward, {InputFlag::Up});
                Add(back, {InputFlag::Down});
                Add(left, {InputFlag::Left});
                Add(right, {InputFlag::Right});
                Add(forward && left, {Flag::UpLeft});
                Add(forward && right, {Flag::UpRight});
                Add(back && left, {Flag::DownLeft});
                Add(back && right, {Flag::DownRight});

                const auto& jump = actors.get<movement::JumpInput>(self);
                Add(jump.held, {Flag::JumpDown, Flag::Jumping, Flag::JumpCurrentRaw, Flag::WantUp});
                Add(Is<movement::JumpStarted>(), {Flag::StartJumping});
                Add(jump.pressed, {Flag::JumpPressedRaw});
                Add(jump.released, {Flag::JumpReleasedRaw});

                const auto& sneak = actors.get<movement::SneakInput>(self);
                Add(sneak.held, {Flag::Sneaking, Flag::SneakDown, Flag::SneakCurrentRaw, Flag::WantDown});
                AddRequest<movement::SneakRequest>(Flag::StartSneaking, Flag::StopSneaking);
                Add(sneak.pressed, {Flag::SneakPressedRaw});
                Add(sneak.released, {Flag::SneakReleasedRaw});

                Add(actors.get<movement::SprintInput>(self).held, {Flag::SprintDown});
                Add(Is<movement::Sprinting>(), {Flag::Sprinting});
                if (const auto* sprint = actors.try_get<movement::SprintRequest>(self)) {
                    Add(*sprint != movement::SprintRequest::Stop, {Flag::StartSprinting});
                    Add(*sprint != movement::SprintRequest::Start, {Flag::StopSprinting});
                }
                AddRequest<movement::SwimRequest>(Flag::StartSwimming, Flag::StopSwimming);
                AddRequest<movement::CrawlRequest>(Flag::StartCrawling, Flag::StopCrawling);
                AddRequest<movement::GlideRequest>(Flag::StartGliding, Flag::StopGliding);

                const auto& state = actors.get<physics::State>(self);
                Add(Is<movement::SpinStarted>(), {Flag::StartSpinAttack});
                Add(Is<movement::SpinEnded>(), {Flag::StopSpinAttack});

                Add(Is<movement::Flying>() && jump.held, {Flag::Ascend});
                Add(Is<movement::Flying>() && sneak.held, {Flag::Descend});
                AddRequest<movement::FlightRequest>(InputFlag::StartFlying, InputFlag::StopFlying);
                Add(state.horizontalCollision, {Flag::HorizontalCollision});
                Add(state.verticalCollision, {Flag::VerticalCollision});
                return std::move(flags);
            }

        private:
            template <class T> bool Is() const {
                return actors.all_of<T>(self);
            }
            void Add(bool on, std::initializer_list<uint32_t> added) {
                if (on)
                    flags.insert(flags.end(), added);
            }
            template <class Request> void AddRequest(uint32_t start, uint32_t stop) {
                if (const auto* request = actors.try_get<Request>(self))
                    flags.push_back(*request == Request::Start ? start : stop);
            }

            const entt::registry& actors;
            entt::entity self;
            std::vector<uint32_t> flags;
        };
    }

    // The player's keys, stick and camera become components.
    void LocalPlayer::ReadInput(GameSession& session, const InputManager& input, const Camera& camera) {
        const bool asleep = session.Player().Sleeping();
        const bool still = asleep || session.Inventory().NeedsStandstill();
        actors.emplace_or_replace<movement::StickInput>(
            self, still ? 0.0f : input.Axis(Action::Forward, Action::Back),
            still ? 0.0f : input.Axis(Action::Right, Action::Left));
        actors.get<movement::JumpInput>(self).update(!asleep && input.IsDown(Action::Jump));
        const bool commanded = input.Commanded(Action::Sneak).has_value();
        actors.get<movement::SneakInput>(self).update(
            sneakToggle && !commanded ? sneakLatch : input.IsDown(Action::Sneak));
        actors.get<movement::SprintInput>(self).update(
            !session.World().betaWorld && (sprintToggle && !commanded ? sprintLatch || input.InjectedDown(Action::Sprint)
                                                        : input.IsDown(Action::Sprint)));
        movement::setFlag<movement::TouchInput>(actors, self, input.Device() == InputDevice::Touch);
        actors.emplace_or_replace<movement::Look>(self, camera.yaw, camera.pitch);
        if (!session.World().betaWorld && itemSlow && input.IsDown(Action::Use) &&
            (!itemSlowUntil || tickCounter < itemSlowUntil))
            actors.emplace_or_replace<movement::ItemUseSlowdown>(
                self, moveTune[movement::MoveRule::ItemSlowdown].value_or(itemSlowModifier));
        else
            actors.remove<movement::ItemUseSlowdown>(self);
    }

    // What the server says about the player becomes components.
    void LocalPlayer::ReadSession(GameSession& session, const std::vector<session::EffectState>& effects) {
        namespace Actor = proto::FlagsMetadataFlags1;
        const auto& abilities = session.Player();
        const auto& vitals = session.Player().vitals;
        const auto actorFlags = abilities.ActorFlags();
        movement::setFlag<movement::Hungry>(actors, self,
                                            vitals.known && vitals.hunger <= 6.0f && !abilities.MayFly());
        movement::setFlag<movement::Blind>(actors, self,
                                           std::ranges::contains(effects, 15, &session::EffectState::id));
        movement::setFlag<movement::ArmorFlyEnabled>(actors, self,
                                                     EnablesFlight(session.Carried().inventory.armor[1]));
        movement::setFlag<movement::FlightToggleEnabled>(
            actors, self, abilities.MayFly() && !session.Spectator() && !Riding());
        movement::setFlag<movement::Instabuild>(actors, self, abilities.Instabuild());
        movement::setFlag<movement::FreezeImmune>(actors, self, WearsLeather(session) || PlaysAs(session, 6));
        auto& sneakSpeed = actors.get<movement::SneakSpeed>(self);
        sneakSpeed.swiftSneak = session.Carried().SwiftSneakEnchant();
        sneakSpeed.chosen = moveTune[movement::MoveRule::SneakFactor];
        movement::setFlag<movement::Immobile>(actors, self, abilities.IsImmobile());
        movement::setFlag<movement::WasFlying>(actors, self, Flying());
        movement::setFlag<movement::Creative>(actors, self, PlaysAs(session, 1));
        movement::setFlag<movement::IgnoresInsideBlocks>(actors, self, PlaysAs(session, 6));
        movement::setFlag<movement::Weightless>(actors, self,
                                                (actorFlags[0] & Actor::AffectedByGravity) == 0);
        movement::setFlag<movement::Tempted>(actors, self, (actorFlags[0] & Actor::Tempted) != 0);
        movement::setFlag<movement::SeeksSpace>(
            actors, self, (actorFlags[1] & proto::FlagsMetadataFlags2::PushTowardsClosestSpace) != 0);
        actors.emplace_or_replace<movement::ClimbAbility>(
            self, movement::ClimbAbility{
                      .ladders = (actorFlags[0] & Actor::CanClimb) != 0,
                      .walls = (actorFlags[0] & Actor::Wallclimbing) != 0,
                      .powderSnow = ItemName(session.Carried().inventory.armor[3]) == "leather_boots",
                  });
        actors.emplace_or_replace<movement::FlySpeed>(
            self, movement::FlySpeed{abilities.FlySpeed(), abilities.VFlySpeed()});
        actors.emplace_or_replace<movement::StatusEffects>(self, MovementStatus(effects));
        actors.emplace_or_replace<physics::Attributes>(self, ServerAttributes(session));
    }

    void LocalPlayer::ApplyMods(GameSession& session, physics::Attributes& attributes) {
        gameMoves = movement::readMoves(actors, self);
        gameMoves[movement::MoveRule::ItemSlowdown] = itemSlowModifier;
        gameMoves[movement::MoveRule::SneakFactor] = std::fmin(
            static_cast<float>(std::max(session.Carried().SwiftSneakEnchant(), 0)) * 0.15f + 0.3f, 1.0f);
        const bool changed = movement::changes(moveTune);
        struct {
            bool flying, noClip;
            float gravityScale = 1, jumpScale = 1;
        } tuned{Flying(), actors.all_of<movement::Spectator>(self)};
        const float gameSpeed = attributes.speed;
        mods::PresentationOverrides::Get().ApplyMovement(tuned, attributes);
        movement::setFlag<movement::NoClip>(actors, self, tuned.noClip);
        if (tuned.gravityScale != 1 || tuned.jumpScale != 1)
            actors.emplace_or_replace<movement::MovementScale>(self, tuned.gravityScale, tuned.jumpScale);
        else
            actors.remove<movement::MovementScale>(self);
        if (changed) {
            // The speed of a mod counts on top of the walking speed.
            const float speedScale = gameSpeed > 0 ? attributes.speed / gameSpeed : 1.0f;
            attributes.speed = gameSpeed;
            movement::tuneMoves(actors, self, gameMoves, moveTune);
            attributes.speed *= speedScale;
        }
    }

    LocalPlayer::TickTrace LocalPlayer::Trace(uint64_t tick) const {
        const auto& move = actors.get<physics::MoveVector>(self);
        const auto* scaffolding = actors.try_get<movement::ScaffoldingContact>(self);
        return {.tick = tick,
                .state = state,
                .forward = move.forward,
                .strafe = move.strafe,
                .jump = actors.get<movement::JumpInput>(self).held,
                .sneak = actors.get<movement::SneakInput>(self).held,
                .sprint = Sprinting(),
                .swimming = Swimming() && !Gliding(),
                .headInWater = actors.all_of<movement::HeadInWater>(self),
                .swimAmount = SwimAmount(),
                .scaffolding = scaffolding ? *scaffolding : movement::ScaffoldingContact{}};
    }

    void LocalPlayer::TickBedrock(GameSession& session, const InputManager& input, const Camera& cameraIn,
                                  const physics::World& world, const BeforeTick& beforeTick) {
        session.Cooldowns().running.Tick();
        const bool asleep = session.Player().Sleeping();
        const int dimension = session.World().DimensionId();
        const bool dimensionChanged = replayDimension && *replayDimension != dimension;
        replayDimension = dimension;
        const bool dimensionChanging = session.World().DimensionChanging();
        const bool savePrediction = !asleep && !Riding() && !dimensionChanged && !dimensionChanging;
        if (!savePrediction)
            history.ticks.clear();
        ApplyAttributeUpdates(session);
        Camera camera = cameraIn;
        forcedYaw.reset();
        forcedPitch.reset();
        if (std::exchange(resetControlPitch, false)) {
            camera.pitch = 0.0f;
            forcedPitch = camera.pitch;
        }
        const uint64_t nextTick = session.Movement().LastAuthTick() + 1;
        const auto tickTeleport = upcoming.takeTeleport(nextTick);
        movement::applyTeleport(actors, self, tickTeleport);
        if (tickTeleport) {
            ++teleportSerial;
            tickTravelDistance = 0.0;
        }
        if (beforeTick)
            beforeTick();
        previous = state;
        const auto effects = session.Player().EffectsAt(session.Movement().LastAuthTick());
        const bool simulate = session.Loading().Initialized() &&
                              session.ColumnSettled(static_cast<int>(std::floor(state.x)) >> 4,
                                                    static_cast<int>(std::floor(state.z)) >> 4) &&
                              !asleep && !dimensionChanging;
        ReadInput(session, input, camera);
        ReadSession(session, effects);
        const bool beta = session.World().betaWorld;
        state.betaMovement = beta;
        if (beta) {
            actors.remove<movement::Sprinting, movement::Swimming, movement::Crawling, movement::Gliding>(
                self);
            actors.get<movement::SwimAmount>(self).value = 0.0f;
        }
        actors.emplace_or_replace<movement::InputTick>(self, nextTick);
        movement::setFlag<movement::Simulated>(actors, self, simulate);
        movement::setFlag<movement::Teleported>(actors, self, tickTeleport.has_value());
        if (Riding() && actors.get<movement::SneakInput>(self).pressed &&
            !(session.Player().InputLocks() & 256u))
            session.Actions().SendLeaveVehicle();

        const auto lids = session.NetLevel().ShulkerLids();
        const physics::LidWorld lidded(world, lids);
        const physics::World& terrain = lids.empty() ? world : lidded;
        actors.ctx().insert_or_assign(movement::Terrain{&terrain});
        ecs::run(version.systems->immerse, actors);
        ecs::run(version.systems->sense, actors);
        ecs::run(version.systems->tick, actors);
        if (beta) {
            // The intent systems also start swimming on double-tap and crawling in low gaps.
            // Strip both the local posture and its request before prediction and packet capture.
            actors.remove<movement::Sprinting, movement::Swimming, movement::Crawling, movement::Gliding,
                          movement::SprintRequest, movement::SwimRequest, movement::CrawlRequest,
                          movement::GlideRequest, movement::ForcedSneak>(self);
        }
        ecs::run(version.systems->prepare, actors);

        const auto& look = actors.get<movement::Look>(self);
        if (look.yaw != camera.yaw)
            forcedYaw = look.yaw;
        if (look.pitch != camera.pitch)
            forcedPitch = look.pitch;
        state.yaw = BedrockYaw(look.yaw);

        auto& attributes = actors.get<physics::Attributes>(self);
        movement::PredictedTick rec;
        attributes.speed = session.Player().movementState.Predict(Sprinting(), freezeStrength, effects);
        rec.movementAttribute = session.Player().movementState;
        if (beta) {
            attributes.maxAutoStep = 0.5f;
            attributes.underwaterSpeed = 0.02f;
            attributes.waterWalkSpeedEnchant = 0;
        }
        ApplyMods(session, attributes);
        if (simulate) {
            auto& starting = actors.get_or_emplace<movement::StartingEffects>(self).effects;
            starting.insert(starting.end(), upcoming.movementEffects.begin(), upcoming.movementEffects.end());
            upcoming.movementEffects.clear();
        }
        rec.orders = movement::Orders(actors, self);
        rec.attributePresence = session.Player().MovementAttributePresence();
        const size_t attributeCount = upcoming.attributes.size();
        const size_t effectCount = upcoming.effects.size();
        rec.effects = effects;
        rec.yaw = state.yaw;
        rec.before = movement::Body(actors, self);
        rec.freeze = freezeStrength;
        rec.teleport = tickTeleport;
        rec.lids = lids;

        rec.motion = upcoming.takeMotion();
        movement::applyMotion(state, rec.motion);

        const auto& stick = actors.get<movement::StickInput>(self);
        TickVehicle(
            session,
            {stick.forward, stick.strafe, actors.get<movement::JumpInput>(self).held, state.yaw, -look.pitch},
            terrain);
        ecs::run(version.systems->travel, actors);
        rec.obstacles = movement::takeObstacles(actors, self);

        rec.freezeRising = actors.get<movement::Freezing>(self).rising;
        session.Entities().MoveLocalEmote({state.x - previous.x, 0, state.z - previous.z});
        const double horizontalTravel = std::hypot(state.x - previous.x, state.z - previous.z);
        const double verticalTravel = state.y - previous.y;
        const double horizontalVelocity = attributes.speed > 0.0f ? std::hypot(state.vx, state.vz) : 0.0;
        walkBob.Tick(horizontalTravel, horizontalVelocity, state.onGround && !Flying(),
                     state.inWater && Sprinting(), verticalTravel, Sneaking());
        // Measure the simulated step, excluding teleports and prediction corrections.
        tickTravelDistance = std::hypot(horizontalTravel, verticalTravel);
        travelDistance += tickTravelDistance;
        ++tickCounter;

        const int bowTicks = fovBow ? static_cast<int>(std::min<uint64_t>(
                                          tickCounter >= itemUseStart ? tickCounter - itemUseStart : 0, 20))
                                    : -1;
        fov.Tick(JavaMovementFovTarget(attributes.speed, session.Player().WalkSpeed(), Flying(), bowTicks,
                                       fovScope && cameraIn.mode == PerspectiveMode::FirstPerson,
                                       fovEffectsEnabled ? 1.0f : 0.0f));

        movement::MoveInput packet;
        packet.flags = MoveReport(actors, self).Flags();
        actors.remove<movement::FlightRequest>(self);

        const auto& move = actors.get<physics::MoveVector>(self);
        packet.moveX = -move.strafe;
        packet.moveZ = move.forward;
        const bool still = asleep || session.Inventory().NeedsStandstill();
        packet.rawX = still ? 0.0f : -input.AxisBeforeServerLocks(Action::Right, Action::Left);
        packet.rawZ = still ? 0.0f : input.AxisBeforeServerLocks(Action::Forward, Action::Back);
        const MoveAxes analog = still ? MoveAxes{} : input.AnalogMovement();
        packet.analogX = -analog.strafe;
        packet.analogZ = analog.forward;
        packet.device = input.Device();
        packet.interaction = input.Interaction();
        packet.yaw = BedrockYaw(look.yaw);
        packet.pitch = BedrockPitch(look.pitch);
        const auto& aim = drawnLook ? *drawnLook : look;
        packet.interactRotation = InteractRotation(BedrockYaw(aim.yaw), BedrockPitch(aim.pitch));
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

        session.Movement().SetPose(packet.position[0], packet.position[1], packet.position[2], packet.yaw,
                                   packet.pitch);
        if (const auto driven = Vehicle()) {
            const auto& vehicle = driven->pose;
            packet.eyeHeight = 0.0f;
            for (int axis = 0; axis < 3; ++axis) {
                packet.position[axis] = static_cast<float>(vehicle.position[axis]);
                packet.delta[axis] = static_cast<float>(vehicle.velocity[axis]);
            }
            packet.vehicleRotation = std::array<float, 2>{vehicle.pitch, vehicle.yaw};
            packet.predictedVehicle = driven->uniqueId;
        }
        if (session.Actions().SendMove(packet)) {
            upcoming.failedFrames = 0;
            // Retain events across short gaps. A send callback can append events for the next tick.
            const auto consume = [](auto& pending, size_t count, auto& recorded) {
                if (pending.size() == count) {
                    recorded.swap(pending);
                    return;
                }
                const auto end = pending.begin() + std::min(count, pending.size());
                std::move(pending.begin(), end, std::back_inserter(recorded));
                pending.erase(pending.begin(), end);
            };
            consume(upcoming.attributes, attributeCount, rec.attributeUpdates);
            consume(upcoming.effects, effectCount, rec.effectUpdates);
            for (auto& update : rec.effectUpdates)
                update = movement::aged(update, nextTick - 1);
            movement::vehicle::stamp(vehicles, session.Movement().LastAuthTick());
            rec.tick = session.Movement().LastAuthTick();
            rec.after = movement::Body(actors, self);
            if (tickObserver)
                tickObserver(Trace(rec.tick));
            if (savePrediction)
                history.record(std::move(rec));
        } else if (++upcoming.failedFrames >= movement::PredictedTicks::kLimit) {
            // No retained tick can bridge this gap. The live state already has these changes.
            history.ticks.clear();
            upcoming.failedFrames = 0;
            upcoming.attributes.clear();
            upcoming.effects.clear();
        }
        if (PERLIN_ENV("PERLIN_MOVEMENT_STATS") && tickCounter % 1200 == 0) {
            const auto& motion = session.Movement();
            Log("move",
                "rss_mib={} tick={} sent={} history={} corrections={} replays={} motions={} vehicle={} "
                "flags={} actions={} attributes={} effects={} impulses={} teleports={} movement_effects={} "
                "failed_frames={}",
                sysinfo::ProcessMemory() >> 20, motion.LastAuthTick(), motion.movePacketsSent,
                history.ticks.size(), motion.CorrectionCount(), correctionReplays, motion.serverMotions.size(),
                motion.vehicleCorrections.size(), motion.pendingInputFlags.size(), motion.pendingBlockActions.size(),
                upcoming.attributes.size(), upcoming.effects.size(), upcoming.motion.size(),
                upcoming.teleports.size(), upcoming.movementEffects.size(), upcoming.failedFrames);
        }
        session.TickLids();
    }

}
