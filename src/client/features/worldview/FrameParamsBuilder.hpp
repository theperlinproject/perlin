#pragma once
#include "util/AndroidFrameBudget.hpp"
#include <glm/gtc/type_ptr.hpp>
#include "client/features/debug/DebugOverlay.hpp"
#include "client/features/mods/ModHost.hpp"
#include "client/features/replay/Studio.hpp"
#include "client/features/worldview/Stage.hpp"
#include "client/features/worldview/ViewEnvironment.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/screen/ScreenHost.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/gfx/BedrockLighting.hpp"
#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/renderer/Environment.hpp"
#include "client/systems/renderer/FogDefs.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ShaderPackCache.hpp"
#include "client/systems/sprites/UiAssets.hpp"

#include <array>
#include <variant>

namespace perlin::worldview {
    class FrameParamsBuilder {
    public:
        struct Deps {
            ServerPacks& serverPacks;
            debug::Overlay& debugOverlay;
            ModHost& modHost;
            replay::Studio& replayStudio;
            ViewEnvironment& view;
            Options& options;
            FogDefs& fogDefs;
            Camera& camera;
            LocalPlayer& player;
            BlockLightFlicker& blockLight;
            float& rainLevel;
            float& previousRainLevel;
            float& thunderLevel;
            float& previousThunderLevel;
            ShaderPackCache& shaderPackCache;
            replay::ReplayController& replayCtl;
        };

        struct ScreenState {
            int frameGen = 1;
            int thermal = -1;
            // The scale of the open pause menu, or zero.
            int menuScale = 0;
        };

        explicit FrameParamsBuilder(Deps deps);
        FrameParamsBuilder(const FrameParamsBuilder&) = delete;
        FrameParamsBuilder& operator=(const FrameParamsBuilder&) = delete;

        void PrepareView(FrameContext& f, const Stage& stage);
        void BuildFrameParams(FrameContext& f, const Stage& stage, const ScreenState& screen);

    private:
        FogState ComputeFrameFog(FrameContext& f, const Stage& stage);
        EffectFog SightEffects(const FrameContext& f, const Stage& stage) const;
        void CollectDynamicLights(FrameContext& f, const Stage& stage, const RenderMotion& motion);
        void FillSettingsParams(FrameContext& f, const Stage& stage, const ScreenState& screen);
        void FillPackAndLightParams(FrameContext& f);
        void FillCameraParams(FrameContext& f, const FogState& fog);
        void FillUpscaleParams(FrameContext& f, const Stage& stage, const ScreenState& screen);
        void FillSkyParams(FrameContext& f, const Stage& stage);
        void FillCloudParams(FrameContext& f, const Stage& stage);
        void FillOverlayParams(FrameContext& f, const Stage& stage);
        void FillTimeAndTileParams(FrameContext& f, const Stage& stage);
        void FillLightmapParams(FrameContext& f, const Stage& stage);

        ServerPacks& serverPacks;
        debug::Overlay& debugOverlay;
        ModHost& modHost;
        replay::Studio& replayStudio;
        ViewEnvironment& view;
        Options& options;
        FogDefs& fogDefs;
        Camera& camera;
        LocalPlayer& player;
        BlockLightFlicker& blockLight;
        float& rainLevel;
        float& previousRainLevel;
        float& thunderLevel;
        float& previousThunderLevel;
        ShaderPackCache& shaderPackCache;
        replay::ReplayController& replayCtl;

        FogState previousFog{};
        uint64_t fogWorld = 0;
        Dimension fogDimension = Dimension::Overworld;
        bool fogHistory = false, previousWater = false;
        float fogTransition = 0.0f;
        std::string fogRoot;
        std::chrono::steady_clock::time_point fogCheck = std::chrono::steady_clock::time_point{};
        glm::dvec3 lastCamera{0.0f};
        bool haveLastCamera = false;
#ifdef __ANDROID__
        platform::AndroidFrameBudget androidBudget;
#endif
        float dynamic = 1.0f;
        double frameMs = 16.0;
        std::chrono::steady_clock::time_point lastChange = std::chrono::steady_clock::time_point{};
        float portalTile = -1;
        float waterTile = -1, flowTile = -1, lavaTile = -1, lavaFlowTile = -1;
        uint64_t tileLibrary = 0;
        size_t tileSources = 0;
        std::vector<uint8_t> lastFoliage;
        EnvironmentSampler environment;
        std::variant<std::monostate, LightmapParams, BedrockLightmapParams> lightmapParams;
        std::array<uint8_t, kLightmapBytes> lightmap{};
    };
}
