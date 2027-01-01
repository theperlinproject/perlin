#pragma once
#include "client/features/audio/AudioDirector.hpp"
#include "client/features/interaction/JavaInteraction.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/hud/HudState.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/player/HeldBuild.hpp"
#include "client/systems/player/HeldDestroy.hpp"
#include "client/systems/player/Interaction.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/player/component/bedrock/interaction/BreakingBlock.hpp"
#include "client/systems/player/component/bedrock/interaction/MiningSpeed.hpp"
#include "client/systems/player/component/bedrock/interaction/MiningStep.hpp"
#include "client/systems/player/component/bedrock/interaction/StartBreakRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/UseRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/UseTarget.hpp"
#include "client/systems/player/component/bedrock/interaction/UsingItem.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/WeatherRenderer.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/ui/HudFeed.hpp"
#include "util/Ecs.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/block/PlacementState.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace perlin::interaction {
    inline ui::GameMode SessionGameMode(const GameSession& session) {
        return ui::GameModeFromProtocol(session.GameType());
    }
    inline ui::GameMode SessionGameMode(const GameSession* session) {
        return session ? SessionGameMode(*session) : ui::GameMode::Survival;
    }

    struct LocalCrack {
        bool active = false;
        int x = 0, y = 0, z = 0, stage = 0;
        float progress = 0.0f;
    };

    struct RecentBreak {
        int x = 0, y = 0, z = 0;
        std::chrono::steady_clock::time_point at;
    };

    struct View {
        const std::unique_ptr<Level>* previewLevel = nullptr;
        const std::vector<entity::Entity>* entities = nullptr;
        bool preview = false;
        // Replays only: whether a seek is catching up, and how far playback moved this frame.
        bool seeking = false;
        float playedSeconds = 0.0f;
    };

    class Player {
        friend struct InteractionTestAccess;

    public:
        struct Deps {
            Options& options;
            BlockPalette& blockPalette;
            ServerBlocks& serverBlocks;
            Input& input;
            InputManager& inputManager;
            Camera& camera;
            LocalPlayer& player;
            entity::EntityRenderer& entityRenderer;
            HandRenderer& handRenderer;
            audio::SoundSystem& sounds;
            audio::AudioDirector& audioDirector;
            particle::ParticleSystem& particles;
            std::unique_ptr<LevelRenderer>& levelRenderer;
            WeatherRenderer& weather;
            const float& rainLevel;
            const float& previousRainLevel;
            std::function<bool()> replayPlaying;
            std::function<bool(abi::InteractKind, int, int, int, int, uint64_t)> dispatchModInteract;
            std::function<void()> vibrateBlockBroken;
        };

        explicit Player(Deps deps);
        Player(const Player&) = delete;
        Player& operator=(const Player&) = delete;

        void UpdateGameInput(FrameContext& f, const View& frameView);
        void TickHeldAttack(GameSession& live);
        void UpdateEatingAndDrinking(FrameContext& f, GameSession& live);
        const UsingItem* ItemInUse() const;
        bool UsesOffhand() const;
        int HeldItemUseTicks() const;
        // Ends the use if the hand no longer holds the item, and returns what it holds.
        const ui::HudItem& SettleHeldUse(GameSession* live, Hand hand);
        void BeginItemUse(GameSession& live, Hand hand, int duration,
                          std::optional<glm::ivec3> brushedBlock = std::nullopt);
        // Only a release tells the server.
        void ReleaseItemUse(GameSession& live);
        void StopItemUse();
        void SlowForItemUse(const GameSession* live);
        void StopBreaking(GameSession* live);
        void SwingHand(bool offhand = false);
        void ShowServerSwing(GameSession& live);
        void DropSelected(GameSession& live, bool wholeStack);
        void StopHeldBuild() {
            heldBuild.Stop();
        }

        // A tick picks its own target; rendering picks with the interpolated camera.
        struct TickAim {
            glm::dvec3 eye, direction;
            EntityOrder order{};
        };
        void AimFrom(GameSession& live, const TickAim& from, const std::vector<entity::Entity>& entities);
        const std::vector<entity::Entity>* VisibleEntities() const {
            return view.entities;
        }
        bool RainingOnPlayer(GameSession& live) const;
        std::string BlockNameAt(GameSession& live, int x, int y, int z) const;
        void FinishBlockBreak(GameSession& live, int x, int y, int z, const std::string& blockName);
        struct Reach {
            double block = 0, entity = 0;
        };
        Reach ReachOf(const GameSession* live, bool creative) const;
        struct Readiness {
            float attack = 1; // 1 when an attack has its full strength
            int useTicks = 0, breakTicks = 0;
        };
        Readiness ReadyState(GameSession& live) const;
        // Tells plugins about the attack on the actor in the crosshair.
        void NoteAttack(GameSession& live, bool charged = true, bool sprintCrits = true) const;

        AimHit aimHit;
        uint32_t selfSwing = 0;
        LocalCrack localCrack;
        RecentBreak lastLocalBreak;

    private:
        void UpdateHotbar(FrameContext& f);
        void UpdateTechnicalBlocks(const ui::HudItem& held, bool creative, GameSession* live);
        void UpdateAim(FrameContext& f, bool spectator, bool creative);
        glm::dvec3 AimDirection(const FrameContext& f) const;
        void ApplyTouchActions();
        Action touchHoldAction = Action::Count;
        void ReadButtons(const FrameContext& f);
        void PassTime(double seconds);
        void LoseInput(FrameContext& f);
        void StopHeldBuilding(GameSession* live);
        void Run(std::span<const ecs::System> systems);
        void UpdateBlockBreaking(FrameContext& f, const ui::HudItem& held, bool creative);
        void AttackOnPress(FrameContext& f, const ui::HudItem& held, bool creative);
        void BreakCreative(GameSession* live, const ui::HudItem& held);
        void BreakSurvival(GameSession& live, const ui::HudItem& held);
        bool StopSurvivalBreak(GameSession& live);
        // Gives up the block without a report: the held button may reach the next one in the same frame.
        void LeaveBlock(GameSession* live);
        void AbortReportedBreak(GameSession* live);
        void StartSurvivalBreak(GameSession& live, const ui::HudItem& held);
        bool AcceptBreak(GameSession& live, const ui::HudItem& held, StartBreakRequest& request);
        MiningSpeed SpeedOf(GameSession& live, const ui::HudItem& held, uint16_t block) const;
        void ReportMining(GameSession& live, const MiningStep& step);
        void SwingAtBlock(GameSession& live);
        bool MinesAimedBlock(GameSession& live, const ui::HudItem& held) const;
        void ShowCrack();
        float BreakStep(GameSession& live, const ui::HudItem& held, const std::string& blockName, bool steady,
                        bool inWater) const;
        void HitBlock(const BreakingBlock& target, const std::string& blockName);
        void ShowBlockBreak(glm::ivec3 cell, uint16_t block);
        void RemoveBrokenBlock(GameSession& live, glm::ivec3 cell);
        void PlayRecordedActions(GameSession& live);
        void PlayRecordedBlockAction(GameSession& live, const session::ReplayClientEvent& event);
        float RecordedBreakStep(GameSession& live);
        void TickRecordedMining(GameSession& live);
        JavaInteraction& Java(GameSession& live);
        std::unique_ptr<JavaInteraction> javaClicks;
        std::optional<TickAim> tickAim;
        bool TrackCreativeHold(GameSession& live, const ui::HudItem& held);
        bool BreakCreativeTarget(GameSession& live, helddestroy::Target target);
        bool ExtinguishTargetFire(GameSession& live, int x, int y, int z, int face);
        struct Click {
            AimHit aim;
            UseTarget target;
            // The block that the held item places, 0 when it places none.
            uint16_t block = 0;
            PlacementPlan plan;
        };
        void UpdateBlockUse(FrameContext& f, bool creative);
        AimHit AimToBuild(FrameContext& f, bool creative, bool& due);
        Click ChooseClick(FrameContext& f, const ui::HudItem& held, bool creative);
        uint16_t BlockInHand(const ui::HudItem& held) const;
        bool MayPlaceOn(const GameSession& live, const ui::HudItem& held, const std::string& clicked) const;
        bool BuildsInto(const Click& click, const physics::Box& body) const;
        bool BuildsIntoEntity(const Click& click, uint64_t self) const;
        bool EntityInside(const GameSession* live, const physics::Box& room, bool countItems) const;
        void AnswerUse(GameSession* live, const ui::HudItem& held, const Click& click, UseRequest request);
        bool InteractWithEntity(GameSession& live, const ui::HudItem& held, const AimHit& aim);
        void UseOnBlock(GameSession* live, const ui::HudItem& held, const Click& click);
        void UseHeldInAir(GameSession& live, const ui::HudItem& held);
        void SwingUsedHand(GameSession& live, const char* source);
        bool UseInAir(GameSession& live, const ui::HudItem& held, bool starts);
        void PressItemKeys(GameSession& live);

        Hand UseHand(GameSession* live) const;
        void HoldItem(Hand hand);
        void DescribeHeldItem(GameSession& live, const ui::HudItem& held);
        bool CanEat(const GameSession& live, const std::string& name) const;
        bool AimTakesUse(GameSession& live, const std::string& name) const;
        bool StartsBeforeMovement(GameSession& live, const std::string& name) const;
        int HeldUseDuration(const ui::HudItem& held, const GameSession& live) const;
        void EndUse(GameSession* live);

        Options& options;
        BlockPalette& blockPalette;
        ServerBlocks& serverBlocks;
        Input& input;
        InputManager& inputManager;
        Camera& camera;
        LocalPlayer& player;
        entity::EntityRenderer& entityRenderer;
        HandRenderer& handRenderer;
        audio::SoundSystem& sounds;
        audio::AudioDirector& audioDirector;
        particle::ParticleSystem& particles;
        std::unique_ptr<LevelRenderer>& levelRenderer;
        WeatherRenderer& weather;
        const float& rainLevel;
        const float& previousRainLevel;
        std::function<bool()> replayPlaying;
        std::function<bool(abi::InteractKind, int, int, int, int, uint64_t)> dispatchModInteract;
        std::function<void()> vibrateBlockBroken;

        heldbuild::HeldBuild heldBuild;
        helddestroy::HeldDestroy heldDestroy;
        // Held Creative breaking does not continue in another world or after a teleport.
        struct BreakScope {
            const GameSession* session = nullptr;
            uint64_t world = 0, teleport = 0;
            int dimension = 0;
            bool operator==(const BreakScope&) const = default;
        } creativeBreakScope;
        std::optional<BreakingBlock> recorded; // the block being mined in the replay
        double recordedElapsed = 0.0;
        const GameSession* recordedSession = nullptr;
        View view;
        float scrollAccum = 0.0f;
        bool previousWheelHotbar = true, previousSpectatorWheel = false;
        int spectatorSpeed = 0;
    };
}
