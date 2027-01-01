#include "util/PackPath.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/resources/BundledShaderPack.hpp"
#include "client/features/packs/PackManager.hpp"
#include "client/systems/audio/AudioEngine.hpp"
#include "world/level/block/Blocks.hpp"
#include "client/systems/javashaders/PackSource.hpp"
#include "client/systems/resources/PackDefinitions.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/JsonScreen.hpp"
#include "util/Paths.hpp"
#include "util/AndroidPerformance.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include "util/Log.hpp"
#include "world/level/lighting/LightRegistry.hpp"

namespace perlin::packs {
    PackManager::PackManager(Deps d)
        : options(d.options), uiAssets(d.uiAssets), texturePack(d.texturePack), serverPacks(d.serverPacks),
          serverBlocks(d.serverBlocks), jsonScreens(d.jsonScreens), mcFont(d.mcFont),
          shaderPack(d.shaderPack), blockRegistry(d.blockRegistry), lightRegistry(d.lightRegistry),
          renderer(d.renderer), levelRenderer(d.levelRenderer), worldWorkers(d.worldWorkers), hud(d.hud),
          entityRenderer(d.entityRenderer), handRenderer(d.handRenderer), hudState(d.hudState),
          audioEngine(d.audioEngine), sounds(d.sounds), stopHeldBuild(std::move(d.stopHeldBuild)),
          chat(d.chat), hudTicks(d.hudTicks), shaderPackCache(d.shaderPackCache),
          modTexturePacks(std::move(d.modTexturePacks)), resourcesReloaded(std::move(d.resourcesReloaded)),
          resetLevelScreens(std::move(d.resetLevelScreens)) {
        choices.Load(paths::DataDir() + "/pack_settings.json");
        texturePack.SetChoices(&choices);
    }

    PackManager::~PackManager() {
        texturePack.SetChoices(nullptr);
    }

    void PackManager::PollPlayerPacks() {
        const bool beta = options.BetaRendering() && options.betaTextures;
        if (betaTextures != beta) {
            betaTextures = beta;
            texturePack.SetBetaTextures(beta);
            if (levelRenderer)
                levelRenderer->ReloadResources(true);
            entityRenderer.ClearCaches();
            uiAssets.ClearItemCache();
            handRenderer.UnloadLevelResources();
            if (hud)
                hud->Reload();
        }
        const uint64_t opened = texturePack.Generation();
        if (unpackedGeneration == opened)
            return;
        unpackedGeneration = opened;
        serverPacks.SetLocal(UnpackDefinitions(texturePack, paths::DataDir() + "/cache/pack_definitions"));
        PackSettingsChanged(false);
    }

    void PackManager::PackSettingsChanged(bool reopen) {
        if (reopen)
            ApplyTexturePacks();
        ActivePackSettings settings;
        for (const PackOptions& pack : texturePack.Options())
            settings.Add(pack, choices);
        entityRenderer.SetPackSettings(std::move(settings));
    }

    namespace {
        std::string TreeStamp(const std::filesystem::path& path) {
            std::error_code ec;
            uint64_t h = 1469598103934665603ull;
            const auto mix = [&h](uint64_t v) {
                h = (h ^ v) * 1099511628211ull;
            };
            if (!std::filesystem::exists(path, ec))
                return "none";
            if (!std::filesystem::is_directory(path, ec)) {
                mix(static_cast<uint64_t>(
                    std::filesystem::last_write_time(path, ec).time_since_epoch().count()));
                mix(std::filesystem::file_size(path, ec));
                return std::to_string(h);
            }
            for (std::filesystem::recursive_directory_iterator
                     it(path, std::filesystem::directory_options::skip_permission_denied, ec),
                 end;
                 !ec && it != end; it.increment(ec)) {
                if (!it->is_regular_file(ec))
                    continue;
                mix(static_cast<uint64_t>(it->last_write_time(ec).time_since_epoch().count()));
                mix(it->file_size(ec));
            }
            return std::to_string(h);
        }
    }

    void PackManager::ApplyTexturePacks() {
        {
            std::string error;

            std::vector<std::string> stack = options.texturePacks;
            for (const std::string& pack : modTexturePacks())
                stack.push_back(pack);

            if (levelRenderer)
                levelRenderer->WaitAssetJob();
            texturePack.OpenStack(paths::DataDir() + "/texturepacks", stack, error);
            if (!error.empty())
                Log("textures", "{} (using default textures)", error);
        }
        if (levelRenderer)
            levelRenderer->ReloadResources(true);
        entityRenderer.ClearCaches();
        uiAssets.ClearItemCache();
        handRenderer.UnloadLevelResources();
        if (hud)
            hud->Reload();
        hotTexStamp.clear();
        resourcesReloaded();
    }

    void PackManager::UnloadServerPacks(bool leavingLevel) {
        if (!leavingLevel) {
            if (serverPacks.HasServerPacks())
                levelUnloadPending = true;
            return;
        }
        Log("packs", "unloading the server's resource packs");

        resetLevelScreens();
        jsonScreens.Reset();
        bool keepVanilla = false;
#ifdef __ANDROID__
        keepVanilla = platform::LowMemoryAndroid() && options.texturePacks.empty() && !texturePack.Active() &&
                      !serverPacks.Mounting() && !serverPacks.HasServerPacks();
#endif
        const bool keptHud = hud && hud->UnloadLevelUi(keepVanilla);
        decltype(levelRenderer->ReleaseAssetJob()) assetJob;
        if (levelRenderer) {
            assetJob = levelRenderer->ReleaseAssetJob();
            levelRenderer->Stop();
            levelRenderer.reset();
        }
        entityRenderer.ClearCaches();
        handRenderer.UnloadLevelResources();
        handRenderer.ForgetHeldItems();
        serverPacks.Clear();
        serverBlocks.Reset();
        serverBlocks.ClearItems();
        if (renderer) {
            renderer->UnloadLevelResources();
            levelRenderer = std::make_unique<LevelRenderer>(*renderer, options, *worldWorkers);
            levelRenderer->FollowAssetJob(std::move(assetJob));
            if (keptHud)
                levelRenderer->DeferVanillaAssets();
            levelRenderer->OnLibrarySwap([&assets = uiAssets](const BlockLibrary* library) {
                if (!assets.VanillaRoot().empty())
                    assets.Configure(assets.VanillaRoot(), library);
            });
        }
        auto& assets = uiAssets;
        const std::string vanilla = assets.VanillaRoot();
        assets.ClearLevelCache();
        assets.Configure(vanilla, levelRenderer ? &levelRenderer->Blocks() : nullptr);
        audioEngine.StopAll();
        if (!keptHud) {
            mcFont.UnloadLevelResources();
            // The menus are drawn before the interface is rebuilt in the background.
            assets.LoadFont(paths::DataDir());
            sounds.DropSamples();
        }
        hudState = {};
        stopHeldBuild();
    }

    void PackManager::CommitTexturePacks(const std::vector<std::string>& pending) {
        if (pending == options.texturePacks)
            return;
        options.texturePacks = pending;
        options.Save();
        ApplyTexturePacks();
    }

    void PackManager::ApplyShaderPack() {
        // Keep showing the current world until the new shaders can draw it (no flash of the
        // built-in renderer, missing chunks or skipped draws in between).
        if (renderer && !shaderSwitchDeferred && !renderer->ShaderSwitchHolding() &&
            renderer->BeginShaderSwitch()) {
            shaderSwitchDeferred = true;
            shaderSwitchSince = Clock::now();
            return;
        }
        shaderSwitchDeferred = false;
        ShaderPack& pack = shaderPack;
        pack.Close();
        shaderPackCache.Invalidate();
        javaPackPending.clear();
        if (!options.shaderPack.empty()) {
            const std::string full = paths::DataDir() + "/shaderpacks/" + options.shaderPack;
            if (!IsBundledName(options.shaderPack) && jshader::LooksLikeJavaPack(full)) {
                javaPackPending = full;
            } else {
                std::string error;
                if (!pack.Open(paths::DataDir() + "/shaderpacks", options.shaderPack, error))
                    Log("shaders", "{} - using the built-in shaders", error);
            }
        }
        if (javaPackPending.empty() && renderer && renderer->JavaShaderPackActive()) {
            renderer->ClearJavaShaderPack();
            if (levelRenderer)
                levelRenderer->RemeshAll();
        }
        if (renderer)
            renderer->ReloadShaders();
        hotShaderStamp.clear();
        if (renderer) {
            renderer->ShaderSwitchApplied(!javaPackPending.empty());
            shaderSwitchSince = Clock::now();
            shaderSwitchChunks = levelRenderer ? levelRenderer->UploadedChunks() : 0;
            shaderSwitchQuietFrames = 0;
        }
    }

    PackManager::ShaderState PackManager::ShaderPackState() const {
        if (!renderer || !startupChecked || shaderSwitchDeferred || !javaPackPending.empty() ||
            renderer->ShaderSwitchHolding() || renderer->JavaShaderPackLoad().active)
            return ShaderState::Loading;
        const bool java = renderer->JavaShaderPackActive() && renderer->JavaShaderPackError().empty();
        return options.shaderPack.empty() || shaderPack.Active() || java ? ShaderState::Ready
                                                                         : ShaderState::Failed;
    }

    void PackManager::SettleShaderSwitch() {
        if (shaderSwitchDeferred) {
            // The snapshot is taken by the next rendered frame; never wait long for it.
            if (renderer->ShaderSwitchCaptured() ||
                Clock::now() - shaderSwitchSince > std::chrono::seconds(1))
                ApplyShaderPack();
            return;
        }
        if (!renderer->ShaderSwitchHolding())
            return;
        bool meshed = true;
        if (levelRenderer) {
            const size_t outstanding = levelRenderer->PendingMeshes() + levelRenderer->PendingChunkColumns() +
                                       levelRenderer->PendingUploads();
            shaderSwitchQuietFrames = outstanding == 0 ? shaderSwitchQuietFrames + 1 : 0;
            // Back to (nearly) every chunk shown before the switch, or nothing left to build for a
            // while (the player moved, or chunks unloaded meanwhile).
            meshed = levelRenderer->UploadedChunks() * 10 >= shaderSwitchChunks * 9 ||
                     shaderSwitchQuietFrames >= 20;
        }
        const bool ready = javaPackPending.empty() && renderer->ShaderSwitchRendererReady() && meshed;
        if (ready || Clock::now() - shaderSwitchSince > std::chrono::seconds(15))
            renderer->EndShaderSwitch();
    }

    void PackManager::PollJavaServerPack(GameSession* live) {
        GameSession* session = live && live->gameEdition() == SessionEdition::Java ? live : nullptr;
        std::string path;
        const bool offered = session && java::Of(*session).javaScreens.TakeDownloadedPack(path);
        if (offered && path == javaServerPack && session->Observers().replayMode) {
            // Seeking in a replay makes a new session with the pack that is already loaded.
            javaPackSession = session;
            java::Of(*session).javaScreens.PackApplied(true);
            return;
        }
        if (session != javaPackSession) {
            javaPackSession = session;
            if (!javaServerPack.empty()) {
                // Minecraft.loadWorld(null): ResourcePackRepository.func_148529_f.
                javaServerPack.clear();
                texturePack.SetServerOverlay({});
                ApplyTexturePacks();
            }
        }
        if (offered) {
            javaServerPack = path;
            texturePack.SetServerOverlay(path);
            ApplyTexturePacks();
            java::Of(*session).javaScreens.PackApplied(texturePack.ServerOverlayLoaded());
        }
    }

    void PackManager::PollJavaPack(GameSession* live) {
        if (!renderer)
            return;
        SettleShaderSwitch();
        if (!startupChecked) {
            startupChecked = true;
            if (!options.shaderPack.empty()) {
                const std::string full = paths::DataDir() + "/shaderpacks/" + options.shaderPack;
                if (!IsBundledName(options.shaderPack) && jshader::LooksLikeJavaPack(full))
                    javaPackPending = full;
                else if (!shaderPack.Active())
                    ApplyShaderPack();
            }
        }
        if (!javaPackPending.empty() && levelRenderer && levelRenderer->Blocks().Complete()) {
            std::string error;
            const std::string path = javaPackPending;

            renderer->SetBlockNameLookup([&palette = blockRegistry](uint16_t id) {
                std::string out = palette.Name(id);
                for (const auto& [key, value] : palette.States(id)) {
                    out += '|';
                    out += key;
                    out += '=';
                    out += PlainStateText(value);
                }
                return out;
            });
            renderer->SetBlockEmissionLookup([&registry = lightRegistry](uint16_t id) {
                return static_cast<int>(registry.Resolve(id).emission);
            });
            if (renderer->SetJavaShaderPack(path, jshader::ReadJavaPackOptions(path), error)) {
                javaPackPending.clear();
                levelRenderer->RemeshAll();
                Log("javapack", "loaded {}", path);
            } else if (!error.contains("atlas is not loaded")) {
                javaPackPending.clear();
                Log("javapack", "{}", error);
                chat.AddMessage("Shader pack failed: " + error, hudTicks);
            }
        }
        if (renderer->JavaShaderPackActive() && live) {
            int dim = std::clamp(live->World().DimensionId(), 0, 2);

            if (const char* forced = std::getenv("PERLIN_DEV_PACK_DIMENSION"))
                dim = std::clamp(std::atoi(forced), 0, 2);
            if (dim != javaPackDimension) {
                javaPackDimension = dim;
                renderer->SetJavaShaderPackDimension(dim == 1 ? "world-1" : dim == 2 ? "world1" : "world0");
                if (levelRenderer)
                    levelRenderer->RemeshAll();
            }
        }
    }

    void PackManager::PollHotReload() {
        if (!options.hotReload)
            return;
        if (options.texturePacks.empty() && options.shaderPack.empty() && !hotScan.valid()) {
            hotTexStamp.clear();
            hotShaderStamp.clear();
            return;
        }
        const auto now = Clock::now();
        if (now - hotPollAt < std::chrono::milliseconds(500))
            return;
        hotPollAt = now;
        const auto scan = [](std::vector<std::string> texturePacks, std::string shaderPack) {
            HotStamps out;
            out.textureNames = texturePacks;
            out.shaderName = shaderPack;
            for (const std::string& name : texturePacks) {
                std::string stamp, error;
                if (!paths::TryPack(paths::DataDir() + "/texturepacks", name, error, [&](const auto& path) {
                        stamp = TreeStamp(path);
                        return true;
                    }))
                    stamp = "invalid";
                out.tex += stamp + ";";
            }
            out.shader = "none";
            if (!shaderPack.empty()) {
                std::string error;
                if (!paths::TryPack(paths::DataDir() + "/shaderpacks", shaderPack, error,
                                    [&](const auto& root) {
                                        std::error_code isDir;
                                        if (std::filesystem::is_directory(root, isDir)) {
                                            out.shader.clear();
                                            for (const char* sub :
                                                 {"dxbc", "glsl", "spirv", "essl", "metal", "pack.json"})
                                                out.shader += TreeStamp(root / sub) + ";";
                                        } else {
                                            out.shader = TreeStamp(root);
                                        }
                                        return true;
                                    }))
                    out.shader = "invalid";
            }
            return out;
        };
        HotStamps stamps;
#if defined(__EMSCRIPTEN__)
        stamps = scan(options.texturePacks, options.shaderPack);
#else
        if (!hotScan.valid()) {
            hotScan = std::async(std::launch::async, scan, options.texturePacks, options.shaderPack);
            return;
        }
        if (hotScan.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        stamps = hotScan.get();
#endif
        if (stamps.textureNames != options.texturePacks || stamps.shaderName != options.shaderPack)
            return;
        const std::string& tex = stamps.tex;
        if (hotTexStamp.empty())
            hotTexStamp = tex;
        else if (tex != hotTexStamp) {
            hotTexStamp = tex;
            Log("hot-reload", "texture packs changed");
            ApplyTexturePacks();
        }
        const std::string& shader = stamps.shader;
        if (hotShaderStamp.empty())
            hotShaderStamp = shader;
        else if (shader != hotShaderStamp) {
            hotShaderStamp = shader;
            Log("hot-reload", "shader pack changed");
            ApplyShaderPack();
        }
    }
}
