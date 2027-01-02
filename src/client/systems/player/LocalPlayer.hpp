#pragma once
#include <limits>
#include "client/systems/camera/Camera.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/input/TurnSteps.hpp"
#include "client/systems/player/RenderMotion.hpp"
#include "client/systems/player/Equipment.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "world/movement/PlayerPhysics.hpp"
#include "client/systems/player/component/shared/Crawling.hpp"
#include "client/systems/player/component/shared/Flying.hpp"
#include "client/systems/player/component/bedrock/GlideBoostRequest.hpp"
#include "client/systems/player/component/shared/Gliding.hpp"
#include "client/systems/player/component/bedrock/Look.hpp"
#include "client/systems/player/component/bedrock/MovingPlayer.hpp"
#include "client/systems/player/component/bedrock/RiptideRequest.hpp"
#include "client/systems/player/component/bedrock/ScaffoldingContact.hpp"
#include "client/systems/player/component/bedrock/SpinAttack.hpp"
#include "client/systems/player/component/bedrock/SwimAmount.hpp"
#include "client/systems/player/component/shared/JumpInput.hpp"
#include "client/systems/player/component/shared/Passenger.hpp"
#include "client/systems/player/component/bedrock/PredictedTick.hpp"
#include "client/systems/player/component/bedrock/vehicle/RiderInput.hpp"
#include "client/systems/player/component/shared/SetFlag.hpp"
#include "client/systems/player/component/shared/Sneaking.hpp"
#include "client/systems/player/component/shared/Sprinting.hpp"
#include "client/systems/player/system/shared/MovementSystems.hpp"
#include "client/systems/player/component/shared/Swimming.hpp"
#include "client/systems/player/component/bedrock/UpcomingUpdates.hpp"
#include "client/systems/player/component/java/WalkDistance.hpp"
#include "client/systems/player/EyeLevel.hpp"
#include "client/systems/player/MoveRules.hpp"
#include "client/systems/player/PlayerFov.hpp"
#include "client/systems/player/VehiclePose.hpp"
#include "client/systems/player/PlayerCorrectionOffset.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"

#include <chrono>
#include <entt/entity/handle.hpp>
#include <vector>
#include <mutex>
#include <optional>

namespace perlin::java {
    class GameSession;
}

namespace perlin {
    class LocalPlayer {
        friend struct MovementProtocolTestAccess;

    public:
        using BeforeTick = std::function<void()>;
        void Update(GameSession& session, InputManager& input, Camera& camera, const BlockLibrary& blocks,
                    float dt, const BeforeTick& beforeTick = {});

        const physics::State& State() const {
            return state;
        }
        RenderMotion RenderedMotion() const {
            auto sample = RenderMotion::Sample(previous, state, accumulator);
            const auto offset = correctionOffset.Sample(sample.alpha);
            for (int i = 0; i < 3; ++i)
                sample.feet[i] += offset[i];
            return sample;
        }
        glm::dvec3 AimEye() const {
            const double t = PartialTick();
            return {previous.x + (state.x - previous.x) * t,
                    previous.y + (state.y - previous.y) * t + eyeOffset,
                    previous.z + (state.z - previous.z) * t};
        }
        float FovModifier() const {
            return fov.Sample(PartialTick());
        }
        // A spyglass slows the camera by as much as it narrows the view.
        float ScopeLook() const {
            return fovScope ? std::clamp(FovModifier(), 0.01f, 1.0f) : 1.0f;
        }
        void SetFovEffects(bool enabled) {
            fovEffectsEnabled = enabled;
        }
        void SetFovItemUse(bool bow, bool scope) {
            fovBow = bow;
            fovScope = scope;
        }
        const WalkBob& Bob() const {
            return walkBob;
        }
        float PartialTick() const {
            return static_cast<float>(std::clamp(accumulator / physics::kTickSeconds, 0.0, 1.0));
        }
        uint64_t TickCount() const {
            return tickCounter;
        }
        double TravelDistance() const {
            return travelDistance - tickTravelDistance * (1.0 - PartialTick());
        }
        bool TraveledLastTick() const {
            return tickTravelDistance > 1e-6;
        }
        uint64_t TeleportSerial() const {
            return teleportSerial;
        }
        bool JumpGait() const {
            return actors.get<movement::JumpInput>(self).held && !Flying();
        }

        glm::vec3 TickDisplacement() const {
            return {static_cast<float>(state.x - previous.x), static_cast<float>(state.y - previous.y),
                    static_cast<float>(state.z - previous.z)};
        }
        size_t PredictionHistorySize() const {
            return history.ticks.size();
        }
        struct TickTrace {
            uint64_t tick;
            const physics::State& state;
            float forward = 0, strafe = 0;
            bool jump = false, sneak = false, sprint = false, swimming = false, headInWater = false;
            float swimAmount = 0;
            movement::ScaffoldingContact scaffolding;
        };
        using TickObserver = std::function<void(const TickTrace&)>;
        void ObserveTicks(TickObserver observer) {
            tickObserver = std::move(observer);
        }
        entt::handle Actor() {
            return {actors, self};
        }
        const Equipment& Equipped() const {
            return equipment;
        }
        Equipment& Equipped() {
            return equipment;
        }
        void ReadEquipment(const GameSession& session);
        float EyeHeight(const GameSession& session) const;
        bool Sneaking() const {
            return actors.all_of<movement::Sneaking>(self);
        }
        // The key is down, whatever the pose is.
        bool SneakHeld() const {
            return actors.get<movement::SneakInput>(self).held;
        }
        bool Sprinting() const {
            return actors.all_of<movement::Sprinting>(self);
        }
        bool InWater() const {
            return state.inWater;
        }
        bool Swimming() const {
            return actors.all_of<movement::Swimming>(self);
        }
        float SwimAmount() const {
            return actors.get<movement::SwimAmount>(self).value;
        }
        bool Riding() const {
            return actors.all_of<movement::Passenger>(self);
        }

        void SetCameraControl(int scheme, float cameraYaw) {
            using Scheme = movement::CameraSteering::Scheme;
            const auto next = static_cast<Scheme>(scheme);
            auto& steering = actors.get<movement::CameraSteering>(self);
            if (next != steering.scheme)
                resetControlPitch =
                    next == Scheme::CameraRelativeStrafe || next == Scheme::PlayerRelativeStrafe;
            steering = {next, cameraYaw};
        }
        void RequestCameraControlPitchReset() {
            resetControlPitch = true;
        }
        void SetCameraView(std::optional<std::array<float, 3>> direction) {
            cameraView = direction;
        }
        void SetToggleModes(bool sprint, bool sneak) {
            sprintToggle = sprint;
            sneakToggle = sneak;
        }
        bool SprintLatched() const {
            return sprintToggle && sprintLatch;
        }
        bool SneakLatched() const {
            return sneakToggle && sneakLatch;
        }
        bool Flying() const {
            return actors.all_of<movement::Flying>(self);
        }
        bool Gliding() const {
            return actors.all_of<movement::Gliding>(self);
        }
        bool Crawling() const {
            return actors.all_of<movement::Crawling>(self);
        }

        void SetItemSlow(bool slow, uint32_t duration = 0, bool restart = false, float modifier = 0.35f) {
            if (slow && (!itemSlow || restart))
                itemSlowUntil = duration ? tickCounter + duration : 0;
            if (!slow || !duration)
                itemSlowUntil = 0;
            itemSlow = slow;
            itemSlowModifier = slow ? modifier : 0.35f;
        }
        void Sit(const glm::dvec3& seat);
        void StandUp();
        void BeginItemUse() {
            itemUseStart = tickCounter;
        }

        void ReleaseTrident(int riptideLevel, bool raining) {
            if (riptideLevel > 0 && tickCounter - itemUseStart >= 10 && (state.inWater || raining) &&
                !Riding())
                actors.emplace_or_replace<movement::RiptideRequest>(self, riptideLevel);
        }

        void UseFirework() {
            if (Gliding())
                actors.emplace_or_replace<movement::GlideBoostRequest>(self);
        }
        // The distance on foot in the last Java tick.
        float WalkedLastTick() const {
            const auto* walked = actors.try_get<movement::WalkDistance>(self);
            return walked ? walked->lastTick() : 0.0f;
        }
        bool SpinAttack() const {
            return actors.all_of<movement::SpinAttack>(self);
        }
        bool NeedsMobBoxes() const {
            return actors.any_of<movement::RiptideRequest, movement::SpinAttack>(self);
        }
        void SwapMobBoxes(std::vector<physics::Box>& boxes) {
            actors.get<movement::NearbyMobs>(self).boxes.swap(boxes);
        }

        // What plugins change in the Bedrock step. The Java step never reads it.
        void SetMoveTune(const movement::MoveTune& tune) {
            moveTune = tune;
        }
        // What the game used in the last Bedrock tick, before any plugin changed it.
        const movement::MoveValues& GameMoves() const {
            return gameMoves;
        }

        void ModMotion(bool add, double x, double y, double z, bool ax, bool ay, bool az);
        void ModTeleport(double x, double y, double z, bool keepVelocity);
        void ReplayPlace(double px, double py, double pz) {
            state.x = px;
            state.y = py;
            state.z = pz;
            state.vx = state.vy = state.vz = 0;
            state.onGround = false;
        }

        float EyeOffset() const {
            return eyeOffset;
        }
        // Bedrock mouse look keeps fractional turns until the camera is published.
        void Look(Camera& camera, LookDelta turn, float step, bool continuous = false);
        // Java 1.8.9 uses Entity.setAngles with a sensitivity scale of f1 * 0.15.
        // Preserve fractional input from platforms that report it.
        void JavaLook(Camera& camera, float yawDegrees, float pitchDegrees, float degreesPerCount, bool continuous = false);
        // EntityPlayer.attackTargetEntityWithCurrentItem on a target whose client-side
        // attackEntityFrom succeeds: knockback slows the attacker and ends sprinting.
        void JavaAttackKnockback(java::GameSession& session);
        float JavaYaw() const {
            return javaYaw;
        }
        float JavaPitch() const {
            return javaPitch;
        }
        // EntityLivingBase.rotationYawHead: the yaw of the last completed tick. 1.8.9 picks the
        // block or entity under the crosshair with it at the start of a tick.
        float JavaHeadYaw() const {
            return javaHeadYaw;
        }
        // Entity.getPositionEyes(1): the simulated position, not the rendered one.
        glm::dvec3 JavaTickEye(double height) const {
            return {state.x, state.y + height, state.z};
        }

    private:
        void SyncJavaRotation(const Camera& camera);
        float javaYaw = 0.0f, javaPitch = 0.0f, javaHeadYaw = 0.0f;
        float javaCameraYaw = std::numeric_limits<float>::quiet_NaN(),
              javaCameraPitch = std::numeric_limits<float>::quiet_NaN();
        TurnSteps turnSteps;
        struct ModCommand {
            bool teleport = false, add = false, keep = false, ax = true, ay = true, az = true;
            double x = 0, y = 0, z = 0;
        };
        std::mutex modMutex;
        std::vector<ModCommand> modQueue;
        void ApplyModCommands();
        void SetGliding(bool on) {
            movement::setFlag<movement::Gliding>(actors, self, on);
        }
        void SetSprinting(bool on) {
            movement::setFlag<movement::Sprinting>(actors, self, on);
        }
        void SetSneaking(bool on) {
            movement::setFlag<movement::Sneaking>(actors, self, on);
        }
        void ReceiveJavaMotion(GameSession& session, Camera& camera, const session::ServerMotion& motion);
        void ReceiveBedrockMotion(GameSession& session, Camera& camera, const session::ServerMotion& motion);
        bool ReplayTeleport(GameSession& session, const session::ServerMotion& motion);
        bool CorrectPosition(GameSession& session, const session::ServerMotion& motion);
        void MoveNow(GameSession& session, const session::ServerMotion& motion);
        void FollowServer(const session::ServerMotion& motion);
        void ReportPose(GameSession& session) const;
        void EnterWorld(GameSession& session, Camera& camera, const BlockLibrary& blocks);
        void EnterJavaWorld(java::GameSession& session, Camera& camera, const BlockLibrary& blocks);
        void ReadToggles(const InputManager& input);
        void ReceiveUpdates(GameSession& session, Camera& camera);
        void PlaceCamera(const session::VersionRules& rules, Camera& camera);
        float SeatedEyeHeight(const GameSession& session) const;
        void WatchPlacement(const session::ServerMotion& motion);
        void CheckPlacement(const Level& level, const physics::World& world);
        void ApplyAbilityUpdates(const GameSession& session);
        void ApplyAttributeUpdates(GameSession& session);
        void ApplyEffectUpdates(GameSession& session);
        void ApplyMovementEffectUpdates(GameSession& session);
        void ApplyMovementFlagUpdates(GameSession& session);
        void ApplyBodySizeUpdates(GameSession& session);
        void ReplayFrom(GameSession& session, size_t first);
        void ApplyVehicleCorrections(GameSession& session);

        struct Driven {
            int64_t uniqueId;
            uint64_t runtimeId;
            movement::vehicle::VehiclePose pose;
        };
        std::optional<Driven> Vehicle() const;
        void SteerVehicle(const entity::EntityTracker& tracker, const entity::Entity* ridden,
                          movement::RiderInput rider);
        void TickVehicle(GameSession& session, const movement::RiderInput& rider,
                         const physics::World& world);
        void ReadInput(GameSession& session, const InputManager& input, const Camera& camera);
        void ReadSession(GameSession& session, const std::vector<session::EffectState>& effects);
        void ApplyMods(GameSession& session, physics::Attributes& attributes);
        TickTrace Trace(uint64_t tick) const;
        void ShowVehicle(GameSession& session);
        void Tick(GameSession& session, const InputManager& input, const Camera& camera,
                  const physics::World& world, const BeforeTick& beforeTick = {}) {
            (this->*version.tick)(session, input, camera, world, beforeTick);
        }
        void TickBedrock(GameSession& session, const InputManager& input, const Camera& camera,
                         const physics::World& world, const BeforeTick& beforeTick);

        void ResetJavaMovement();
        void TickJava(GameSession& session, const InputManager& input, const Camera& camera,
                      const physics::World& world, const BeforeTick& beforeTick);
        void MoveJava(java::GameSession& session, const InputManager& input, const physics::World& world);
        void ReadJavaInput(const java::GameSession& session, const InputManager& input,
                           const std::optional<entity::Entity>& mount);
        void ReadJavaPlayer(const java::GameSession& session);
        void ReadJavaTerrain(java::GameSession& session, const physics::World& world);
        void MoveJavaLids(java::GameSession& session, const physics::World& world);
        void SendJavaActions(java::GameSession& session);
        void SendJavaMove(java::GameSession& session, const std::optional<entity::Entity>& mount,
                          bool oldSprint, bool oldSneak);

        std::optional<int> replayDimension;
        PlayerCorrectionOffset correctionOffset;

        const BlockLibrary* blocksPtr = nullptr;
        int correctionReplays = 0;
        entt::registry actors;
        entt::registry vehicles;
        const entt::entity self = movement::spawn(actors, movement::MovingPlayer{});
        physics::State& state = actors.get<physics::State>(self);
        physics::State& previous = actors.get<movement::PreviousState>(self).state;
        Equipment& equipment = actors.emplace<Equipment>(self);
        movement::PredictedTicks& history = actors.emplace<movement::PredictedTicks>(self);
        movement::UpcomingUpdates& upcoming = actors.emplace<movement::UpcomingUpdates>(self);

        // The parts of a tick that differ by version, chosen when the session starts.
        struct Version {
            void (LocalPlayer::*tick)(GameSession&, const InputManager&, const Camera&, const physics::World&,
                                      const BeforeTick&);
            void (LocalPlayer::*receive)(GameSession&, Camera&, const session::ServerMotion&);
            const movement::MovementSystems* systems;
        };
        static const Version bedrockVersion;
        static Version javaVersion(java::Version version);
        Version version = bedrockVersion;
        std::optional<uint64_t> worldSeen;
        double accumulator = 0.0;
        WalkBob walkBob;
        uint64_t tickCounter = 0;
        uint64_t teleportSerial = 0;
        double travelDistance = 0.0;
        double tickTravelDistance = 0.0;

        // The last far teleport. A fall soon after it is logged with the blocks below.
        struct Placement {
            glm::dvec3 at;
            uint64_t tick;
        };
        std::optional<Placement> placement;
        TickObserver tickObserver;

        PlayerFov fov;
        bool fovEffectsEnabled = true, fovBow = false, fovScope = false;
        uint32_t abilitiesSeq = 0;
        std::optional<float> forcedYaw;
        std::optional<float> forcedPitch;
        bool resetControlPitch = false;
        std::optional<std::array<float, 3>> cameraView;
        std::optional<movement::Look> drawnLook;
        bool sprintToggle = false, sneakToggle = false, sprintLatch = false, sneakLatch = false;
        bool itemSlow = false;
        float itemSlowModifier = 0.35f;
        uint64_t itemSlowUntil = 0;
        movement::MoveTune moveTune;
        movement::MoveValues gameMoves = movement::kUsualMoves;
        float eyeOffset = static_cast<float>(physics::kStandEye);
        EyeLevel eyeLevel;
        uint64_t itemUseStart = 0;

        float& freezeStrength = actors.get<movement::Freezing>(self).strength;
        void SyncFreeze(GameSession& session);
    };
}
