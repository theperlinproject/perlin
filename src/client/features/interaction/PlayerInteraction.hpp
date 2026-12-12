#pragma once
#include "client/features/audio/AudioDirector.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/model/HudState.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/player/HeldBuild.hpp"
#include "client/systems/player/HeldDestroy.hpp"
#include "client/systems/player/Interaction.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/WeatherRenderer.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace perlin::interaction {
    struct LocalCrack {
        bool active = false;
        int x = 0, y = 0, z = 0, stage = 0;
        float progress = 0.0f;
    };

    struct Mining {
        bool breaking = false;
        int x = 0, y = 0, z = 0, face = 1;
        float progress = 0.0f;
        int delayTicks = 0;
        int hitTicks = 0;
        double breakClock = 0, useClock = 0, swingClock = 0;
        std::string javaItem;
        int javaSlot = -1, javaEfficiency = 0;
        uint16_t javaBlock = 0;
    };

    // Click state shared by Java sessions.
    struct JavaController {
        bool hitting = false;     // isHittingBlock
        int x = 0, y = -1, z = 0; // currentBlock
        float damage = 0.0f;      // curBlockDamageMP
        float stepSound = 0.0f;   // stepSoundTickCounter
        int hitDelay = 0;         // blockHitDelay
        int leftClickCounter = 0; // Minecraft.leftClickCounter
        int rightClickDelay = 0;  // Minecraft.rightClickDelayTimer
        java::Slot item;          // currentItemHittingBlock
        int attackPresses = 0, usePresses = 0, pickPresses = 0, dropPresses = 0, swapPresses = 0;
        bool dropAll = false;
    };

    struct RecentBreak {
        int x = 0, y = 0, z = 0;
        std::chrono::steady_clock::time_point at;
    };

    struct View {
        const std::unique_ptr<Level>* previewLevel = nullptr;
        const std::vector<entity::Entity>* entities = nullptr;
        bool preview = false;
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
            ui::HudState& hudState;
            entity::EntityRenderer& entityRenderer;
            HandRenderer& handRenderer;
            audio::SoundSystem& sounds;
            audio::AudioDirector& audioDirector;
            particle::ParticleSystem& particles;
            std::unique_ptr<LevelRenderer>& levelRenderer;
            WeatherRenderer& weather;
            const float& rainLevel;
            const float& previousRainLevel;
            int& previewSlot;
            std::function<bool()> replayPlaying;
            std::function<bool(abi::InteractKind, int, int, int, int, uint64_t)> dispatchModInteract;
            std::function<void()> vibrateBlockBroken;
        };

        explicit Player(Deps deps);
        Player(const Player&) = delete;
        Player& operator=(const Player&) = delete;

        void UpdateGameInput(FrameContext& f, const View& frameView);
        void TickCreativeBreaking(GameSession& live);
        // Java sessions: the click handling of Minecraft.runTick, run before each player tick.
        void TickJavaInput(GameSession& live);
        void UpdateEatingAndDrinking(FrameContext& f, GameSession& live);
        void StopBreaking(GameSession* live);
        void SwingHand();
        void DropSelected(GameSession& live, bool wholeStack);
        void StopHeldBuild() {
            heldBuild.Stop();
        }

        AimHit aimHit;
        uint32_t selfSwing = 0;
        LocalCrack localCrack;
        RecentBreak lastLocalBreak;
        bool usingItem = false;
        bool offhandUse = false;

    private:
        void UpdateHotbar(FrameContext& f);
        void UpdateTechnicalBlocks(const ui::HudItem& held, bool creative, GameSession* live);
        void UpdateAim(FrameContext& f, bool spectator, bool creative);
        glm::dvec3 AimDirection(const FrameContext& f) const;
        void ApplyTouchActions();
        Action touchHoldAction = Action::Count;
        void UpdateBlockBreaking(FrameContext& f, const ui::HudItem& held, bool creative);
        void UpdateJavaInput(GameSession& live);
        void UpdateJavaItemUse(GameSession& live);
        void JavaSwing(GameSession& live, bool offhand = false);
        std::string JavaBlockName(GameSession& live, int x, int y, int z) const;
        float JavaRelativeHardness(GameSession& live, int x, int y, int z, uint16_t raw) const;
        bool JavaHittingPosition(GameSession& live, int x, int y, int z) const;
        bool JavaMayEdit(GameSession& live, int x, int y, int z) const;
        bool JavaDestroyBlock(GameSession& live, int x, int y, int z);
        void JavaClickBlockCreative(GameSession& live, int x, int y, int z, int face);
        bool JavaClickBlock(GameSession& live, int x, int y, int z, int face);
        bool JavaDamageBlock(GameSession& live, int x, int y, int z, int face);
        void JavaResetBlockRemoving(GameSession& live);
        void JavaSendClickBlockToController(GameSession& live, bool leftClick);
        void JavaClickMouse(GameSession& live);
        void JavaAttack1201(GameSession& live, const entity::Entity& target, bool charged);
        bool JavaCanBlockBePlaced(GameSession& live, int block, int x, int y, int z, int face);
        bool JavaCanPlaceItemBlock(GameSession& live, const java::Slot& held, int x, int y, int z, int face);
        bool JavaItemOnUse(GameSession& live, const java::Slot& held, int x, int y, int z, int face, float hx,
                           float hy, float hz, bool offhand = false);
        bool JavaRightClickBlock(GameSession& live, const java::Slot& held, int x, int y, int z, int face,
                                 float hx, float hy, float hz, bool offhand = false);
        void BeginJavaUse1201(GameSession& live, bool offhand);
        void TickJavaBrush(GameSession& live);
        bool JavaUseHeld1201(GameSession& live, const java::Slot& held, bool offhand);
        bool JavaUseHeld(GameSession& live, const java::Slot& held, bool offhand = false);
        void JavaRightClickMouse(GameSession& live);
        JavaController javaCtl;
        bool TrackCreativeHold(GameSession& live, const ui::HudItem& held);
        bool BreakCreativeTarget(GameSession& live, helddestroy::Target target);
        bool ExtinguishTargetFire(GameSession& live, int x, int y, int z, int face);
        void FinishBlockBreak(GameSession& live, int x, int y, int z, const std::string& blockName);
        void UpdateBlockUse(FrameContext& f, const ui::HudItem& held, bool creative);
        int HeldUseDuration(const ui::HudItem& held, GameSession& live) const;
        void UpdateHeldItemMovement(bool active, const std::string& name, GameSession& live);
        void BeginHeldItemUse(const ui::HudItem& held, GameSession& live);
        void StopHeldItemUse();
        void ReconcileHeldItemUse(const ui::HudItem& held);
        bool RainingOnPlayer(GameSession& live) const;
        void ReleaseHeldItem(GameSession* live, const ui::HudItem& held, const float eye[3]);

        Options& options;
        BlockPalette& blockPalette;
        ServerBlocks& serverBlocks;
        Input& input;
        InputManager& inputManager;
        Camera& camera;
        LocalPlayer& player;
        ui::HudState& hudState;
        entity::EntityRenderer& entityRenderer;
        HandRenderer& handRenderer;
        audio::SoundSystem& sounds;
        audio::AudioDirector& audioDirector;
        particle::ParticleSystem& particles;
        std::unique_ptr<LevelRenderer>& levelRenderer;
        WeatherRenderer& weather;
        const float& rainLevel;
        const float& previousRainLevel;
        int& previewSlot;
        std::function<bool()> replayPlaying;
        std::function<bool(abi::InteractKind, int, int, int, int, uint64_t)> dispatchModInteract;
        std::function<void()> vibrateBlockBroken;

        heldbuild::HeldBuild heldBuild;
        helddestroy::HeldDestroy heldDestroy;
        const GameSession* creativeBreakSession = nullptr;
        uint64_t creativeBreakWorld = 0, creativeBreakTeleport = 0;
        int creativeBreakDimension = 0;
        Mining mining;
        View view;
        float scrollAccum = 0.0f;
        bool previousWheelHotbar = true, previousSpectatorWheel = false;
        int spectatorSpeed = 0;
        uint64_t useStartTick = 0;
        int useDuration = 0;
        bool useConsumed = false, useWasHeld = false;
        bool useRestartBlocked = false;
        bool repeatAirUse = false;
        std::string useItemName;
        int useItemSlot = 0;
        bool useItemOffhand = false;

        std::chrono::steady_clock::time_point lastUseSent{};
        uint64_t javaNextUseTick = 0;
        uint64_t lastBuildAt = 0;
        glm::ivec3 lastBuildCell{0, -1000, 0};
    };
}
