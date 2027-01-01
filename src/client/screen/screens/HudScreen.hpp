#pragma once
#include "client/screen/ScreenHost.hpp"
#include "client/screen/screens/WorldVolumeView.hpp"
#include "client/screen/screens/forms/FormScreen.hpp"
#include "client/screen/screens/inventory/InventoryScreen.hpp"
#include "client/screen/screens/pause/PauseScreen.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/screen/ScreenManager.hpp"
#include "client/screen/screens/inventory/CreativeScreen.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/HudAnimation.hpp"
#include "client/systems/hud/Motion.hpp"

namespace perlin {
    struct AimHit;
    class LocalPlayer;
}

namespace perlin::screen {
    class HudScreen {
    public:
        // What plugins change about the paper doll. The offset is in GUI pixels, the turn in degrees.
        struct PaperDollTune {
            bool hidden = false;
            float dx = 0, dy = 0, scale = 1, yaw = 0;
        };
        struct Deps {
            ui::UiAssets& uiAssets;
            const bool& headUnderwater;
            ui::HudAnimation& hudAnim;
            Options& options;
            InputManager& inputManager;
            std::unique_ptr<ui::Hud>& hud;
            ui::HudState& hudState;
            Camera& camera;
            std::unique_ptr<FrameLoop>& loop;
            float& hudPartial;
            const LocalPlayer& player;
            ui::ChatLog& chat;
            screen::FormScreen& form;
            screen::InventoryScreen& inventory;
            screen::PauseScreen& pause;
            std::function<void(ui::HudState&)> applyModSlotOverlays;
            std::function<void(ui::HudState&)> applyModHud;
            std::function<bool()> worldCovered;
            std::function<bool()> replayHidesHud;
            std::function<bool()> replayThroughEyes;
            std::unique_ptr<RenderContext>& renderer;
            std::unique_ptr<LevelRenderer>& levelRenderer;
            entity::EntityRenderer& entityRenderer;
            std::optional<entity::Entity>& dollSelf;
            screen::Manager& screens;
            replay::ReplayController& replayCtl;
            std::function<void(int, int)> drawModTint;
            std::function<void(int, int, bool)> drawModGfx;
            std::function<void(const FrameContext&, entity::EntityRenderer::FrameIn&)> describeOwnPlayer;
            const AimHit* aimHit = nullptr;
            // Draws an item over the screen in the pose of JavaActivationPose, in screen pixels.
            std::function<void(const ui::HudItem&, const glm::mat4&)> drawActivatedItem;
            std::function<void(const entity::EntityRenderer::FrameIn&, int, int)> drawModDolls;
            std::function<PaperDollTune()> tunePaperDoll;
        };

        explicit HudScreen(Deps deps);
        HudScreen(const HudScreen&) = delete;
        HudScreen& operator=(const HudScreen&) = delete;

        void TickHud();
        void EnsureUi(FrameContext& f);
        void Present(FrameContext& f, int fbW, int fbH);
        void FillFrameHud(FrameContext& f);

    private:
        void FillHudChat(ui::HudState& s);
        void FillPreviewHud(ui::HudState& s);
        void FillHudVitals(ui::HudState& s, GameSession& live);
        // Refill in place so item names, enchants and lore retain their storage between frames.
        void FillHudInventory(ui::HudState& s, GameSession* live);
        void FillHudLocator(ui::HudState& s, GameSession& live);
        void FillHudTabList(ui::HudState& s, GameSession& live);
        void FillHudHeldName(ui::HudState& s);
        void FillHudPickNotice(ui::HudState& s, GameSession& live);
        void FillHudTitleText(ui::HudState& s, GameSession& live);
        void FillHudState(ui::HudState& s, GameSession* live, bool preview);

        motion::Selection selection;
        motion::TextSlide itemSlide, actionSlide;
        ui::UiAssets& uiAssets;
        const bool& headUnderwater;
        ui::HudAnimation& hudAnim;
        Options& options;
        InputManager& inputManager;
        std::unique_ptr<ui::Hud>& hud;
        ui::HudState& hudState;
        Camera& camera;
        std::unique_ptr<FrameLoop>& loop;
        float& hudPartial;
        const LocalPlayer& player;
        ui::ChatLog& chat;
        screen::FormScreen& form;
        screen::InventoryScreen& inventory;
        screen::PauseScreen& pause;
        std::function<void(ui::HudState&)> applyModSlotOverlays;
        std::function<void(ui::HudState&)> applyModHud;
        std::function<bool()> worldCovered;
        std::function<bool()> replayHidesHud;
        std::function<bool()> replayThroughEyes;
        std::unique_ptr<RenderContext>& renderer;
        std::unique_ptr<LevelRenderer>& levelRenderer;
        entity::EntityRenderer& entityRenderer;
        int lastGuiW = 0, lastGuiH = 0;
        std::optional<entity::Entity>& dollSelf;
        screen::Manager& screens;
        replay::ReplayController& replayCtl;
        std::function<void(int, int)> drawModTint;
        std::function<void(int, int, bool)> drawModGfx;
        std::function<void(const FrameContext&, entity::EntityRenderer::FrameIn&)> describeOwnPlayer;
        const AimHit* aimHit;
        std::function<void(const ui::HudItem&, const glm::mat4&)> drawActivatedItem;
        std::function<void(const entity::EntityRenderer::FrameIn&, int, int)> drawModDolls;
        std::function<PaperDollTune()> tunePaperDoll;
        double hudRetry = 0;
        bool hudBootstrap = false;

        session::ScreenAnimation screenAnimation;
        // What Java Edition fixes when the animation starts.
        struct {
            ui::HudItem item;
            glm::vec2 drift{0.0f};
        } activation;
        struct {
            int effect = -1;
            uint32_t assets = 0, texture = 0;
        } activationIcon;
        void TakeScreenAnimation(GameSession* live);
        void DrawScreenAnimation(GameSession* live, int fbW, int fbH);
        uint32_t ActivationIcon(int effect);
        GuiDataState::Notice pickNotice;
        int pickNoticeTicks = 0;
        entity::EntityRenderer::FrameIn dollFrame(const FrameContext& f, const glm::dvec3& camera) const;
        // A lying player is drawn higher in a menu, in GUI pixels.
        float dollLift(const entity::Entity& doll) const;
        void DrawPaperDoll(FrameContext& f, int fbW, int fbH);
        // The models of the open screen, which fade out with it after it closes.
        struct ScreenDoll {
            entity::Entity entity;
            float centerX = 0, feetY = 0, pixelsPerBlock = 0;
            std::array<int, 4> clip{};
        };
        std::vector<ScreenDoll> screenDolls;
        bool replayingDolls = false;
        void DrawScreenDoll(const entity::EntityRenderer::FrameIn& in, const entity::Entity& actor,
                            float x, float y, float scale, std::array<int, 4> clip);
        // Actor displays in the HUD and pack screens, and the interactive local player preview.
        void DrawPackPlayer(FrameContext& f, int fbW, int fbH);
        // A preview the pointer turns starts slightly to the side, as in Bedrock's own screens.
        struct PreviewTurn {
            float yaw = 30.0f, lastX = 0.0f;
            bool held = false, turning = false;
        } previewTurn;
        // The HUD and the open screen, with the parts of the world that packs show between their controls.
        void RenderInterface(FrameContext& f, int fbW, int fbH);
        WorldVolumeView worldVolumes;
        void DrawJavaMap(GameSession& live, int fbW, int fbH);
        // The map in the hand and what it was built from.
        struct HeldMap {
            float left = 0, top = 0, pixel = 0;
            std::vector<uint32_t> pixels;
            std::vector<java::MapIcon> icons;
            std::vector<UiVertex> vertices;
            MeshSphere sphere;
            bool Shows(const session::MapView& map, float x, float y, float scale) const;
        } heldMap;
        bool PaperDollActive(GameSession& live);
        struct {
            std::chrono::steady_clock::time_point last;
            double remaining = 0.0;
            uint64_t armor = 0;
            bool started = false;
        } paperDollTimer;
        std::unordered_set<std::string> logged;
    };
}
