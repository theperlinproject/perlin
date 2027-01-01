#pragma once
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/resources/PackSettings.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/ui/JsonScreen.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/lighting/LightRegistry.hpp"
#include "client/systems/audio/AudioEngine.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/hud/HudState.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/player/HeldBuild.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/resources/ShaderPackCache.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/Hud.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace perlin::packs {
    class PackManager {
    public:
        struct Deps {
            Options& options;
            ui::UiAssets& uiAssets;
            TexturePack& texturePack;
            ServerPacks& serverPacks;
            ServerBlocks& serverBlocks;
            ui::JsonScreens& jsonScreens;
            ShaderPack& shaderPack;
            BlockRegistry& blockRegistry;
            LightRegistry& lightRegistry;
            std::unique_ptr<RenderContext>& renderer;
            std::unique_ptr<LevelRenderer>& levelRenderer;
            std::unique_ptr<ThreadPool>& worldWorkers;
            std::unique_ptr<ui::Hud>& hud;
            entity::EntityRenderer& entityRenderer;
            HandRenderer& handRenderer;
            ui::HudState& hudState;
            audio::AudioEngine& audioEngine;
            audio::SoundSystem& sounds;
            ui::ChatLog& chat;
            const uint64_t& hudTicks;
            ShaderPackCache& shaderPackCache;
            std::function<void()> stopHeldBuild;
            std::function<std::vector<std::string>()> modTexturePacks;
            std::function<void()> resourcesReloaded;
            std::function<void()> resetLevelScreens;
        };

        explicit PackManager(Deps deps);
        PackManager(const PackManager&) = delete;
        PackManager& operator=(const PackManager&) = delete;
        ~PackManager();

        PackChoices& Choices() {
            return choices;
        }
        // Hands the settings to the renderer. The packs only open again for another folder of theirs.
        void PackSettingsChanged(bool reopen);
        void PollPlayerPacks();

        void ApplyTexturePacks();
        void CommitTexturePacks(const std::vector<std::string>& pending);
        void ApplyShaderPack();
        enum class ShaderState { Loading, Ready, Failed };
        // Whether the shader pack chosen in the options is the one drawing the world.
        ShaderState ShaderPackState() const;
        void UnloadServerPacks(bool leavingLevel = false);
        void PollJavaPack(GameSession* live);
        // Applies a Java server resource pack once downloaded; removes it when the session ends.
        void PollJavaServerPack(GameSession* live);
        void PollHotReload();

        bool TakeLevelUnloadPending() {
            return std::exchange(levelUnloadPending, false);
        }
        void RequestLevelUnload() {
            levelUnloadPending = true;
        }
        void MarkTexturesStale() {
            hotTexStamp = "reload";
        }
        std::string& JavaPackPending() {
            return javaPackPending;
        }

        LightRegistry& Lights() const {
            return lightRegistry;
        }

    private:
        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        struct HotStamps {
            std::string tex, shader;
            std::vector<std::string> textureNames;
            std::string shaderName;
        };

        Options& options;
        ui::UiAssets& uiAssets;
        TexturePack& texturePack;
        ServerPacks& serverPacks;
        ServerBlocks& serverBlocks;
        ui::JsonScreens& jsonScreens;
        ShaderPack& shaderPack;
        BlockRegistry& blockRegistry;
        LightRegistry& lightRegistry;
        std::unique_ptr<RenderContext>& renderer;
        std::unique_ptr<LevelRenderer>& levelRenderer;
        std::unique_ptr<ThreadPool>& worldWorkers;
        std::unique_ptr<ui::Hud>& hud;
        entity::EntityRenderer& entityRenderer;
        HandRenderer& handRenderer;
        ui::HudState& hudState;
        audio::AudioEngine& audioEngine;
        audio::SoundSystem& sounds;
        std::function<void()> stopHeldBuild;
        ui::ChatLog& chat;
        const uint64_t& hudTicks;
        ShaderPackCache& shaderPackCache;
        std::function<std::vector<std::string>()> modTexturePacks;
        std::function<void()> resourcesReloaded;
        std::function<void()> resetLevelScreens;

        PackChoices choices;
        bool betaTextures = false;
        uint64_t unpackedGeneration = 0;
        std::string javaPackPending;
        std::string javaServerPack;
        // A shader switch waits one frame for the renderer's snapshot of the world, then the
        // snapshot stays on screen until the new shaders draw and the chunks have been rebuilt.
        void SettleShaderSwitch();
        bool shaderSwitchDeferred = false;
        TimePoint shaderSwitchSince{};
        size_t shaderSwitchChunks = 0;
        int shaderSwitchQuietFrames = 0;
        const GameSession* javaPackSession = nullptr;
        int javaPackDimension = 0;
        bool startupChecked = false;
        bool levelUnloadPending = false;
        std::future<HotStamps> hotScan;
        TimePoint hotPollAt;
        std::string hotTexStamp, hotShaderStamp;
    };
}
