#pragma once
#include "client/systems/config/Options.hpp"
#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/renderer/DynamicLights.hpp"
#include "client/systems/renderer/Environment.hpp"
#include "client/systems/renderer/FogDefs.hpp"
#include "client/systems/renderer/Fog.hpp"
#include "world/level/BiomeWeather.hpp"

#include <glm/glm.hpp>

#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace perlin {
    namespace frame {
        constexpr float kMaxFrameDelta = 0.1f;
        constexpr float kDefaultFrameDelta = 0.016f;
        constexpr float kNoonTick = 6000.0f;

        constexpr float kHorizonHeight = 63.0f;
        constexpr float kFlatHorizonHeight = -64.0f;
        constexpr auto kTitleInterval = std::chrono::milliseconds(500);
    }

    struct FrameContext {
        std::chrono::steady_clock::time_point frameStart;
        float dt = frame::kDefaultFrameDelta;
        float javaSimulationDt = frame::kDefaultFrameDelta;
        int width = 0, height = 0;
        GameSession* live = nullptr;
        bool localPaused = false;
        bool worldCapture = false;
        ThreadPool* frameWorkers = nullptr;
        bool sceneStorm = false;
        std::span<const entity::Entity> sceneActors;
        size_t sceneDrawn = 0, sceneConsidered = 0;
        // Seconds since start that stop while the local game is paused. Entity
        // animation, capes, hurt flashes and texture animation use this clock so
        // they freeze in the pause menu like the reference clients.
        double gameSeconds = 0.0;
        double worldTicks = frame::kNoonTick;
        bool underwater = false, eyeInLava = false, eyeInPowderSnow = false;
        FogType fogType = FogType::Air;
        FogMedium biomeFog;
        EffectFog sight;
        std::optional<int> nightVisionTicks;
        bool fireResistance = false;
        std::string eyeBiome = "minecraft:plains";
        std::optional<BiomeWeather> eyeClimate;
        int eyePrecipitation = -1;
        // Ticks of the view clock in this frame, and the part of the next one.
        int viewTicks = 0;
        float partial = 0.0f, rain = 0.0f, thunder = 0.0f;
        // Set during a replay: the ticks it played this frame. The hand follows them instead of real time,
        // so slow motion, pauses and faster playback apply to it.
        std::optional<int> replayTicks;
        float handPartial = 0.0f;
        Dimension dimension = Dimension::Overworld;
        Environment env;
        glm::mat4 handViewEffect{1.0f};
        glm::mat4 viewProjection{1.0f};
        Frustum frustum{};
        glm::vec3 eye{0.0f};
        GraphicsSettings graphics;
        std::vector<dynlight::Light> dyn;
        int dynMode = 0;
        FrameParams params{};
        entity::Entity* self = nullptr;
        entity::Entity* fpSelf = nullptr;
        std::optional<float> bedrockSleepTime;
        std::optional<CameraPose> playerViewBeforeOverride;
        bool cameraDetached = false;
        // Only the preview scene sets these.
        struct {
            bool showSelf = false, showOutline = false, burning = false;
        } preview;
    };
}
