#pragma once
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/selftest/Check.hpp"
#include "client/selftest/SelfTestGlobals.hpp"
namespace perlin::interaction {
    struct InteractionTestAccess {
        static void Hotbar(Player& player, FrameContext& frame);
        static void BlockUse(Player& player, FrameContext& frame, const View& view, const ui::HudItem& held);
        static void BreakTick(Player& player, FrameContext& frame, const ui::HudItem& held);
        static void ReadyUseRepeat(Player& player);
    };
}
namespace perlin::selftest {
    struct InteractionRig {
        Options options;
        Input input;
        InputManager inputManager{input, options};
        Camera camera;
        LocalPlayer player;
        ui::HudState hudState;
        entity::EntityRenderer entityRenderer;
        HandRenderer handRenderer;
        audio::AudioEngine engine;
        audio::SoundSystem sounds{engine};
        particle::ParticleSystem particles;
        WeatherRenderer weather;
        std::unique_ptr<LevelRenderer> levelRenderer;
        float rain = 0.0f, previousRain = 0.0f;
        int previewSlot = 0;
        bool replaying = false;
        std::vector<abi::InteractKind> modInteractions;
        bool modConsumes = false;
        int vibrations = 0;
        audio::AudioDirector director;
        interaction::Player interactionPlayer;
        InteractionRig();
        std::unique_ptr<Level> previewLevel;
        std::vector<entity::Entity> entities;
        uint64_t tick = 0;

        interaction::View View(bool preview);

        void Press(Action action);

        void Idle();

        void Update(GameSession* live, bool preview = false);
    };
    void CheckHeldItemUse(Checker& t);
}
