#include "client/screen/screens/ScreenInternal.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include "client/systems/javashaders/ShaderScreens.hpp"
#include "util/Log.hpp"
#include "util/Platform.hpp"
#include <algorithm>
#include <cmath>

#include "client/screen/screens/pause/options/OptionsModel.hpp"
#include "client/systems/config/RenderResolution.hpp"
#include "client/systems/config/AntiAliasing.hpp"

namespace perlin::screen {
    using namespace options_detail;

    namespace {
        void AddVideoDisplay(OptionsModel& m, Options& options) {
            m.Header("Display");
#ifndef PERLIN_MOBILE
            m.Toggle(i18n::TrOr("options.fullscreen", "Fullscreen"), options.fullscreen);
#endif
            m.Toggle(i18n::TrOr("options.vsync", "VSync"), options.vsync);
            m.Slider(options.frameGen != "off" ? "Max Real Framerate"
                                               : i18n::TrOr("options.framerateLimit", "Max Framerate"),
                     options.maxFps == 0 ? i18n::TrOr("options.framerateLimit.max", "Unlimited")
                                         : std::to_string(options.maxFps) + " fps",
                     options.maxFps == 0 ? 1.0f : static_cast<float>(options.maxFps - 10) / 250.0f,
                     [&options](float f) {
                         const int steps = static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 25.0f));
                         options.maxFps = steps >= 25 ? 0 : 10 + steps * 10;
                     });
            m.Slider("Background FPS",
                     options.backgroundFps == 0 ? std::string("Same as focused")
                                                : std::to_string(options.backgroundFps) + " fps",
                     options.backgroundFps == 0 ? 1.0f
                                                : static_cast<float>(options.backgroundFps - 5) / 115.0f,
                     [&options](float f) {
                         const int steps = static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 23.0f));
                         options.backgroundFps = steps >= 23 ? 0 : 5 + steps * 5;
                     });
            m.rows.push_back({std::string("GUI Scale"),
                              options.guiScale == 0 ? i18n::TrOr("options.guiScale.auto", "Auto")
                                                    : std::to_string(options.guiScale),
                              -1.0f, [&options](float, bool click) {
                                  if (!click)
                                      return;
                                  size_t at = 0;
                                  for (size_t i = 0; i < std::size(kGuiScales); i++)
                                      if (kGuiScales[i] == options.guiScale)
                                          at = i;
                                  options.guiScale = kGuiScales[(at + 1) % std::size(kGuiScales)];
                              }});
            m.Slider(i18n::TrOr("options.gamma", "Brightness"),
                     options.gamma <= 0.01f   ? i18n::TrOr("options.gamma.min", "Moody")
                     : options.gamma >= 0.99f ? i18n::TrOr("options.gamma.max", "Bright")
                                              : Percent(options.gamma),
                     options.gamma, [&options](float f) {
                         options.gamma = Snap(f, 100.0f);
                     });
            m.Slider(i18n::TrOr("options.glintSpeed", "Glint Speed"), Percent(options.glintSpeed),
                     options.glintSpeed, [&options](float f) {
                         options.glintSpeed = Snap(f, 100.0f);
                     });
            m.Slider(i18n::TrOr("options.glintStrength", "Glint Strength"), Percent(options.glintStrength),
                     options.glintStrength, [&options](float f) {
                         options.glintStrength = Snap(f, 100.0f);
                     });
            m.Slider(i18n::TrOr("options.accessibility.menu_background_blurriness", "Menu Blur"),
                     std::to_string(options.menuBlur), static_cast<float>(options.menuBlur) / 10.0f,
                     [&options](float f) {
                         options.menuBlur = static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 10.0f));
                     });
        }

        void AddVideoWorld(OptionsModel& m, Options& options, GameSession* live) {
            m.Header("World");
            const int maxDistance = platform::RenderDistanceLimit(128);
            const auto distanceToSlider = [maxDistance](int d) {
                const float t = static_cast<float>(d - 2) / static_cast<float>(maxDistance - 2);
                return std::sqrt(std::clamp(t, 0.0f, 1.0f));
            };
            m.Slider(i18n::TrOr("options.renderDistance", "Render Distance"),
                     std::to_string(options.renderDistance) + " " + i18n::TrOr("options.chunks", "chunks") +
                         (live && live->Loading().GrantedRadius() > 0 &&
                                  live->Loading().GrantedRadius() < options.renderDistance
                              ? " (server: " + std::to_string(live->Loading().GrantedRadius()) + ")"
                              : ""),
                     distanceToSlider(options.renderDistance), [&options, live, maxDistance](float f) {
                         f = std::clamp(f, 0.0f, 1.0f);
                         const int distance =
                             2 + static_cast<int>(std::lround(f * f * static_cast<float>(maxDistance - 2)));
                         if (distance != options.renderDistance) {
                             options.renderDistance = distance;
                             if (live) {
                                 live->SetChunkRadius(options.renderDistance);
                                 live->SetMaxViewDistance(std::max(32, options.renderDistance));
                                 live->RequestChunkRadiusNow();
                             }
                         }
                     });
            m.Toggle(i18n::TrOr("options.graphics.fancy", "Fancy Graphics"), options.fancyGraphics);
            m.Toggle("Better Grass", options.betterGrass);
            m.Toggle("Cull Inner Leaves", options.cullInnerLeaves);
            m.Toggle(i18n::TrOr("perlin.options.customSkies", "Custom Skies"), options.customSkies);
            m.Choice("Glass", options.glass,
                     {{"normal", "Normal"},
                      {"connected", "Connected"},
                      {"connectedClear", "Connected Clear"},
                      {"clear", "Clear"}});
            m.Toggle(i18n::TrOr("options.renderClouds", "Clouds"), options.clouds);
            m.Slider("Cloud Range",
                     std::to_string(options.cloudRange) + " " + i18n::TrOr("options.chunks", "chunks"),
                     static_cast<float>(options.cloudRange - 2) / 126.0f, [&options](float f) {
                         options.cloudRange =
                             2 + static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 126.0f));
                     });
            m.Toggle(i18n::TrOr("perlin.options.joinOlderServers", "Join Older Servers"),
                     options.joinOlderServers);
            if (live)
                live->SetJoinOlderServers(options.joinOlderServers);
        }

        void AddVideoLighting(OptionsModel& m, Options& options) {
            m.Header("Lighting & Shadows");
            m.Choice("Lighting Style", options.lightingStyle, {{"java", "Java"}, {"bedrock", "Bedrock"}});
            {
                static const char* const kQuality[5] = {"Off", "Low", "Medium", "High", "Ultra"};
                m.Slider("Shadow Quality", kQuality[std::clamp(options.shadowQuality, 0, 4)],
                         static_cast<float>(options.shadowQuality) / 4.0f, [&options](float f) {
                             options.shadowQuality =
                                 static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 4.0f));
                         });
            }
            m.Slider("Shadow Distance",
                     options.shadowDistance == 0 ? std::string("Auto")
                                                 : std::to_string(options.shadowDistance),
                     static_cast<float>(options.shadowDistance) / 256.0f, [&options](float f) {
                         options.shadowDistance =
                             static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 64.0f)) * 4;
                     });
            m.Toggle("Mob & Player Shadows", options.shadowEntities);
            m.Toggle(i18n::TrOr("options.entityShadows", "Entity Shadows"), options.shadows);
            m.Slider("Bloom",
                     options.bloom <= 0.001f ? i18n::TrOr("options.off", "OFF") : Percent(options.bloom),
                     options.bloom, [&options](float f) {
                         options.bloom = Snap(f, 20.0f);
                     });
            m.Slider("Held Item Light", std::to_string(options.heldLight),
                     static_cast<float>(options.heldLight) / 15.0f, [&options](float f) {
                         options.heldLight = static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 15.0f));
                     });
            m.Choice("Dynamic Lights", options.dynamicLights,
                     {{"off", "Off"}, {"fast", "Fast (4 lights)"}, {"fancy", "Fancy (8 lights)"}});
        }

        void AddVideoCamera(OptionsModel& m, Options& options) {
            m.Header("Camera");
            m.Toggle("Bedrock Animations", options.bedrockAnimations);
            m.Toggle(i18n::TrOr("options.viewBobbing", "View Bobbing"), options.hand.viewBobbing);
            m.Toggle(i18n::TrOr("perlin.options.bobCamera", "Camera Bobbing"), options.hand.bobCamera);
            m.Toggle("Jump Tilt", options.jumpTilt);
            m.Slider(i18n::TrOr("options.motionBlur", "Motion Blur"),
                     options.motionBlur <= 0.001f ? i18n::TrOr("options.off", "OFF")
                                                  : Percent(options.motionBlur),
                     options.motionBlur, [&options](float f) {
                         options.motionBlur = Snap(f, 100.0f);
                     });
            m.Toggle(i18n::TrOr("perlin.options.fovAffectsGameplay", "FOV Affects Gameplay"),
                     options.fovEffects);
            m.Slider(i18n::TrOr("options.damageTilt", "Damage Tilt"),
                     Percent(static_cast<float>(options.damageTilt) / 100.0f),
                     static_cast<float>(options.damageTilt) / 100.0f, [&options](float f) {
                         options.damageTilt =
                             static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 100.0f));
                     });
            m.Toggle(i18n::TrOr("perlin.options.damageTint", "Damage Tint"), options.damageTint);
            m.Toggle(i18n::TrOr("perlin.options.thirdCrosshair", "Third Person Crosshair"),
                     options.thirdPersonCrosshair);
            m.Toggle(i18n::TrOr("perlin.options.thirdNametag", "Third Person Nametag"),
                     options.thirdPersonNametag);
            m.Toggle(i18n::TrOr("perlin.options.nametagBackground", "Nametag Background"),
                     options.nametagBackground);
            m.Toggle(i18n::TrOr("perlin.options.nametagShadow", "Nametag Text Shadow"),
                     options.nametagShadow);
            m.Toggle(i18n::TrOr("perlin.options.perlinBadges", "Perlin User Badges"), options.perlinBadges);
        }

        void AddVideoZoom(OptionsModel& m, Options& options) {
            m.Header("Zoom");
            auto& z = options.zoom;
            m.Slider("Zoom Level", Percent(z.level),
                     (z.level - z.minLevel) / std::max(0.001f, z.maxLevel - z.minLevel), [&options](float f) {
                         auto& zz = options.zoom;
                         zz.level = zz.minLevel + std::round(std::clamp(f, 0.0f, 1.0f) * 100.0f) / 100.0f *
                                                      (zz.maxLevel - zz.minLevel);
                     });
            m.Slider("Zoom In Time",
                     std::to_string(static_cast<int>(std::lround(z.inSeconds * 1000.0f))) + " ms",
                     z.inSeconds / 2.0f, [&options](float f) {
                         options.zoom.inSeconds = std::round(std::clamp(f, 0.0f, 1.0f) * 100.0f) / 50.0f;
                     });
            m.Slider("Zoom Out Time",
                     std::to_string(static_cast<int>(std::lround(z.outSeconds * 1000.0f))) + " ms",
                     z.outSeconds / 2.0f, [&options](float f) {
                         options.zoom.outSeconds = std::round(std::clamp(f, 0.0f, 1.0f) * 100.0f) / 50.0f;
                     });
            m.Choice("Zoom Easing", z.easing,
                     {{"linear", "Linear"},
                      {"cubic", "Cubic"},
                      {"quint", "Quint"},
                      {"sine", "Sine"},
                      {"smooth", "Smooth"}});
            m.Slider("Zoom Scroll Step", Percent(z.scrollStep), z.scrollStep / 0.9f, [&options](float f) {
                options.zoom.scrollStep = std::round(std::clamp(f, 0.0f, 1.0f) * 90.0f) / 100.0f;
            });
            m.Slider("Zoom Smoothing", std::to_string(static_cast<int>(std::lround(z.smoothing))),
                     z.smoothing / 30.0f, [&options](float f) {
                         options.zoom.smoothing = std::round(std::clamp(f, 0.0f, 1.0f) * 30.0f);
                     });
            m.Toggle("Zoom Reset On Press", options.zoom.resetOnPress);
            m.Toggle("Cinematic Camera", options.zoom.cinematic);
            m.Toggle("Scale Sensitivity", options.zoom.scaleSensitivity);
        }

        void AddVideoPerformance(OptionsModel& m, Options& options) {
            m.Header("Performance");
            const int percent = resolution::Clamp(options.renderResolution);
            m.Slider("Internal Render Scale", std::to_string(percent) + "%", resolution::ToSlider(percent),
                     [&options](float f) {
                         options.renderResolution = resolution::FromSlider(f);
                     });
            const int aa = antialiasing::Clamp(options.antiAliasing);
            m.Slider("Anti-aliasing", aa == 0 ? "OFF" : std::to_string(aa), antialiasing::ToSlider(aa),
                     [&options](float f) {
                         options.antiAliasing = antialiasing::FromSlider(f);
                     });
            static constexpr const char* upscaleIds[] = {"off", "bilinear", "bicubic", "fsr1", "temporal"};
            static constexpr const char* upscaleNames[] = {"OFF", "Bilinear", "Bicubic", "FSR 1.0",
                                                           "Temporal"};
            int upscaleIndex = 0;
            for (int i = 1; i < 5; ++i)
                if (options.upscaler == upscaleIds[i])
                    upscaleIndex = i;
            if (options.upscaler == "taa")
                upscaleIndex = 4;
            m.Slider("Upscaler", upscaleNames[upscaleIndex], static_cast<float>(upscaleIndex) / 4.0f,
                     [&options](float f) {
                         options.upscalerUserSelected = true;
                         options.upscaler =
                             upscaleIds[static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 4.0f))];
                     });
            if (upscaleIndex != 0) {
                m.Slider("Target FPS",
                         options.upscaleTargetFps <= 0 ? i18n::TrOr("options.off", "OFF")
                                                       : std::to_string(options.upscaleTargetFps),
                         static_cast<float>(options.upscaleTargetFps) / 360.0f, [&options](float f) {
                             const int v =
                                 static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 72.0f)) * 5;
                             options.upscaleTargetFps = v < 20 ? 0 : v;
                         });
                m.Slider("Sharpness",
                         options.upscaleSharpness <= 0 ? i18n::TrOr("options.off", "OFF")
                                                       : std::to_string(options.upscaleSharpness) + "%",
                         static_cast<float>(options.upscaleSharpness) / 100.0f, [&options](float f) {
                             options.upscaleSharpness =
                                 static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 100.0f));
                         });
            }
            {
                const int gen = options.frameGen == "4x"   ? 4
                                : options.frameGen == "3x" ? 3
                                : options.frameGen == "2x" ? 2
                                                           : 1;
                const std::string label =
                    gen == 1 ? i18n::TrOr("options.off", "OFF") : "Up to " + std::to_string(gen) + "x";
                m.Slider("Frame Generation", label, static_cast<float>(gen - 1) / 3.0f, [&options](float f) {
                    const int g = 1 + static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 3.0f));
                    options.frameGen = g == 4 ? "4x" : g == 3 ? "3x" : g == 2 ? "2x" : "off";
                });
            }
        }
    }

    void PauseScreen::BuildVideoOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("options.videoTitle", "Video Settings");
        auto modes = services.fullscreenModes();
        const auto selected = services.options.fullscreenMode;
        if (!modes.modes.empty()) {
            const float fraction = modes.Fraction(selected);
            const auto label = display::SelectionLabel(modes, selected);
            m.Slider("Fullscreen Resolution", label, fraction, [this, modes = std::move(modes)](float f) {
                services.options.fullscreenMode = modes.FromSlider(f);
            });
            m.rows.back().wide = true;
            m.rows.back().numericInput = false;
        }
        AddVideoDisplay(m, services.options);
        AddVideoWorld(m, services.options, live);
        AddVideoLighting(m, services.options);
        AddVideoCamera(m, services.options);
        AddVideoZoom(m, services.options);
        AddVideoPerformance(m, services.options);
#ifdef PERLIN_SINGLEPLAYER
        m.Header(i18n::TrOr("perlin.benchmark.header", "Benchmark"));
        m.rows.push_back(
            {i18n::TrOr("perlin.benchmark.run", "Run Benchmark (60 s)"),
             services.benchmarkRunning() ? i18n::TrOr("perlin.benchmark.running", "running") : std::string(),
             -1.0f, [this](float, bool click) {
                 if (!click || services.benchmarkRunning())
                     return;
                 host.screens.Close(*this);
                 services.startBenchmark(bench::Settings{});
             }});
#endif
    }

    void PauseScreen::BuildResourcePacksOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("resourcePack.title", "Resource Packs");
        const std::string dir = paths::DataDir() + "/texturepacks";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        m.Header("Active (top wins)");
        if (services.options.texturePacks.empty())
            m.rows.push_back({"Default textures", "", -1.0f, [](float, bool) {}});
        for (size_t i = 0; i < services.options.texturePacks.size(); i++) {
            const std::string name = services.options.texturePacks[i];
            m.rows.push_back({"Raise: " + name, "", -1.0f, [this, i](float, bool click) {
                                  if (click && i > 0) {
                                      std::swap(services.options.texturePacks[i],
                                                services.options.texturePacks[i - 1]);
                                      services.options.Save();
                                      services.applyTexturePacks();
                                  }
                              }});
            m.rows.push_back({"Remove: " + name, "", -1.0f, [this, i](float, bool click) {
                                  if (click && i < services.options.texturePacks.size()) {
                                      services.options.texturePacks.erase(
                                          services.options.texturePacks.begin() + static_cast<long>(i));
                                      services.options.Save();
                                      services.applyTexturePacks();
                                  }
                              }});
        }
        m.Header("Available");
        std::vector<std::string> found;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            const std::string ext = entry.path().extension().string();
            if (entry.is_directory(ec) || ext == ".zip" || ext == ".mcpack")
                found.push_back(entry.path().filename().string());
        }
        std::ranges::sort(found);
        for (const std::string& name : found) {
            if (std::ranges::find(services.options.texturePacks, name) != services.options.texturePacks.end())
                continue;
            m.rows.push_back({name, "Add", -1.0f, [this, name](float, bool click) {
                                  if (click) {
                                      services.options.texturePacks.insert(
                                          services.options.texturePacks.begin(), name);
                                      services.options.Save();
                                      services.applyTexturePacks();
                                  }
                              }});
        }
        m.rows.push_back({"Folder", dir, -1.0f, [](float, bool) {}});
    }

    void PauseScreen::BuildShaderPacksOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("perlin.shaderPacks", "Shader Packs");
        const std::string dir = paths::DataDir() + "/shaderpacks";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        m.rows.push_back({"Built-in Shaders", services.options.shaderPack.empty() ? "Active" : "Use", -1.0f,
                          [this](float, bool click) {
                              if (click) {
                                  services.options.shaderPack.clear();
                                  services.options.Save();
                                  services.applyShaderPack();
                              }
                          }});
        std::vector<std::string> found;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            const std::string ext = entry.path().extension().string();
            if (entry.is_directory(ec) || ext == ".zip")
                found.push_back(entry.path().filename().string());
        }
        std::ranges::sort(found);
        for (const std::string& name : found)
            m.rows.push_back({name, services.options.shaderPack == name ? "Active" : "Use", -1.0f,
                              [this, name](float, bool click) {
                                  if (click) {
                                      services.options.shaderPack = name;
                                      services.options.Save();
                                      services.applyShaderPack();
                                  }
                              }});
        m.rows.push_back({"Folder", dir, -1.0f, [](float, bool) {}});
    }

    void PauseScreen::BuildJavaShaderSettingsOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("perlin.shaders.settings.title", "Shader Pack Settings");
        static std::map<std::string, std::string> javaEdits;
        static std::string javaEditsPack;
        static std::vector<std::string> screenStack;
        static bool javaDirty = false;
        if (javaEditsPack != services.options.shaderPack) {
            javaEditsPack = services.options.shaderPack;
            javaEdits.clear();
            screenStack.clear();
            javaDirty = false;
        }
        const std::string packPath = paths::DataDir() + "/shaderpacks/" + services.options.shaderPack;
        const std::shared_ptr<jshader::ShaderPackInstance> inst = services.renderer->JavaShaderPackInstance();
        const auto tip = [&](const std::string& text) {
            if (text.empty())
                return;
            packUi.modRowTips.resize(m.rows.size());
            packUi.modRowTips[m.rows.size() - 1] = text;
        };
        const auto save = [packPath] {
            auto all = jshader::ReadJavaPackOptions(packPath);
            for (const auto& kv : javaEdits)
                all[kv.first] = kv.second;
            jshader::WriteJavaPackOptions(packPath, all);
            javaDirty = true;
        };
        const bool shift = host.input.IsKeyDown(Key::Shift);
        const auto header = [&](const std::string& text) {
            m.Header(text);
        };
        if (!inst) {
            const std::string err = services.renderer->JavaShaderPackError();
            header(err.empty() ? std::string("The pack is still loading") : err);
            return;
        }
        jshader::OptionValues current = inst->Overrides();
        for (const auto& kv : javaEdits)
            current[kv.first] = kv.second;

        const std::string screen = screenStack.empty() ? std::string() : screenStack.back();
        const jshader::ScreenLayout layout = jshader::BuildScreen(*inst, screen);
        m.columns = layout.columns;

        const std::string applyLabel = javaDirty ? "\xC2\xA7"
                                                   "e" +
                                                       i18n::TrOr("perlin.shaders.apply", "Apply Changes")
                                                 : i18n::TrOr("perlin.shaders.reload", "Reload Shaders");
        m.rows.push_back({"< " + i18n::TrOr("gui.back", "Back"), "", -1.0f, [](float, bool click) {
                              if (click && !screenStack.empty())
                                  screenStack.pop_back();
                          }});
        m.rows.back().locked = screenStack.empty();
        m.rows.back().wide = false;
        m.rows.push_back(
            {i18n::TrOr("perlin.shaders.resetAll", "Reset"), "", -1.0f, [this, packPath](float, bool click) {
                 if (!click)
                     return;
                 javaEdits.clear();
                 jshader::WriteJavaPackOptions(packPath, {});
                 javaDirty = true;
             }});
        tip("Reset every option of this pack to its default. Apply afterwards to reload the shaders.");
        m.rows.push_back({applyLabel, "", -1.0f, [this, packPath](float, bool click) {
                              if (!click)
                                  return;
                              javaDirty = false;
                              services.javaPackPending = packPath;
                          }});
        m.rows.back().formatted = true;
        tip("Reload the shader pack with the current options.");
        m.Header("\xC2\xA7"
                 "f" +
                 (layout.title.empty() ? inst->Name() : layout.title));

        const auto profiles = jshader::Profiles(*inst);
        for (const jshader::ScreenEntry& e : layout.entries) {
            switch (e.kind) {
            case jshader::ScreenEntry::Kind::Empty:
                m.rows.push_back({"", "", -1.0f, [](float, bool) {}});
                m.rows.back().locked = true;
                m.rows.back().tab = -1;
                break;
            case jshader::ScreenEntry::Kind::Screen:
                m.rows.push_back({"\xC2\xA7"
                                  "f" +
                                      jshader::ScreenTitle(*inst, e.name) +
                                      " \xC2\xA7"
                                      "7>",
                                  "", -1.0f, [name = e.name](float, bool click) {
                                      if (click)
                                          screenStack.push_back(name);
                                  }});
                m.rows.back().formatted = true;
                tip(jshader::PackLabel(inst->Lang("screen." + e.name + ".comment")));
                break;
            case jshader::ScreenEntry::Kind::Profile: {
                const std::string at = jshader::MatchingProfile(*inst, current);
                size_t idx = profiles.size();
                for (size_t i = 0; i < profiles.size(); i++)
                    if (profiles[i].first == at)
                        idx = i;
                const std::string shown = at.empty() || idx == profiles.size()
                                              ? i18n::TrOr("perlin.shaders.preset.custom", "Custom")
                                              : jshader::ProfileLabel(*inst, at);
                m.rows.push_back({"\xC2\xA7"
                                  "f" +
                                      i18n::TrOr("perlin.shaders.profile", "Profile"),
                                  "\xC2\xA7"
                                  "e" +
                                      shown,
                                  -1.0f, [this, profiles, idx, shift, save](float, bool click) {
                                      if (!click || profiles.empty())
                                          return;
                                      const size_t n = profiles.size();
                                      const size_t next =
                                          idx == n ? 0 : (shift ? (idx + n - 1) % n : (idx + 1) % n);
                                      for (const auto& [k, v] : profiles[next].second)
                                          javaEdits[k] = v;
                                      save();
                                  }});
                m.rows.back().formatted = true;
                tip(jshader::PackLabel(inst->Lang("profile.comment")));
                break;
            }
            case jshader::ScreenEntry::Kind::Option: {
                const jshader::ShaderOption* o = jshader::FindOption(*inst, e.name);
                if (!o)
                    break;
                const std::string value = jshader::OptionValue(*inst, *o, current);
                const std::string label = jshader::OptionLabel(*inst, o->name);
                const std::string shown = jshader::ValueLabel(*inst, *o, value);
                const bool toggle = o->kind == jshader::ShaderOption::Kind::Toggle;
                const std::vector<std::string> values =
                    toggle ? std::vector<std::string>{"false", "true"} : o->values;
                const std::string def = toggle ? (o->defaultOn ? "true" : "false") : o->defaultValue;
                const bool modified = value != def;
                size_t at = 0;
                for (size_t i = 0; i < values.size(); i++)
                    if (values[i] == value)
                        at = i;
                const std::string name = o->name;
                const std::string head = std::string(modified ? "\xC2\xA7"
                                                                "e"
                                                              : "\xC2\xA7"
                                                                "f") +
                                         label;
                std::string valueText;
                if (toggle) {
                    const bool on = value == "true";
                    valueText = std::string(on ? "\xC2\xA7"
                                                 "a"
                                               : "\xC2\xA7"
                                                 "c") +
                                (on ? "On" : "Off");
                    if (!modified)
                        valueText = std::string("\xC2\xA7"
                                                "7") +
                                    (on ? "On" : "Off");
                } else {
                    valueText = std::string(modified ? "\xC2\xA7"
                                                       "e"
                                                     : "\xC2\xA7"
                                                       "7") +
                                shown;
                }
                const auto reset = [name, def, save] {
                    javaEdits[name] = def;
                    save();
                };
                if (!toggle && values.size() > 2 && jshader::IsSlider(*inst, name)) {
                    const float fraction = static_cast<float>(at) / static_cast<float>(values.size() - 1);
                    m.Slider(head, valueText, fraction, [values, name, value, save, shift, reset](float t) {
                        if (shift) {
                            reset();
                            return;
                        }
                        const size_t i = static_cast<size_t>(
                            std::lround(std::clamp(t, 0.0f, 1.0f) * static_cast<float>(values.size() - 1)));
                        if (values[i] == value)
                            return;
                        javaEdits[name] = values[i];
                        save();
                    });
                } else {
                    m.rows.push_back(
                        {head, valueText, -1.0f, [values, at, name, save, shift, reset](float, bool click) {
                             if (!click || values.empty())
                                 return;
                             if (shift) {
                                 reset();
                                 return;
                             }
                             javaEdits[name] = values[(at + 1) % values.size()];
                             save();
                         }});
                }
                m.rows.back().formatted = true;
                tip(jshader::OptionComment(*inst, *o));
                break;
            }
            }
        }
    }

    void PauseScreen::BuildShaderSettingsOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("perlin.shaders.settings.title", "Shader Pack Settings");
        const std::vector<ShaderSetting>& list = services.packCache.Settings(services.options.shaderPack);
        const std::vector<ShaderPreset>& presets = services.packCache.Presets(services.options.shaderPack);
        const auto settingValue = [&](const ShaderSetting& st) {
            const auto found = services.options.shaderSettings.find(st.id);
            return found == services.options.shaderSettings.end() ? st.def
                                                                  : std::clamp(found->second, st.min, st.max);
        };
        const auto engineValue = [&](const std::string& key) -> double {
            if (key == "shadowQuality")
                return services.options.shadowQuality;
            if (key == "shadowDistance")
                return services.options.shadowDistance;
            if (key == "shadowEntities")
                return services.options.shadowEntities ? 1.0 : 0.0;
            if (key == "bloom")
                return services.options.bloom;
            return 0.0;
        };
        if (!presets.empty()) {
            int current = -1;
            for (size_t p = 0; p < presets.size() && current < 0; p++) {
                bool match = true;
                for (const auto& [key, v] : presets[p].engine)
                    match = match && std::fabs(engineValue(key) - v) < 0.01;
                for (const auto& [key, v] : presets[p].settings)
                    for (const ShaderSetting& st : list)
                        if (st.id == key)
                            match =
                                match && std::fabs(settingValue(st) - std::clamp(v, st.min, st.max)) < 0.01;
                if (match)
                    current = static_cast<int>(p);
            }
            m.rows.push_back(
                {i18n::TrOr("perlin.shaders.preset", "Preset"),
                 current < 0 ? i18n::TrOr("perlin.shaders.preset.custom", "Custom") : presets[current].name,
                 -1.0f, [this, &presets, current](float, bool click) {
                     if (!click || presets.empty())
                         return;
                     const ShaderPreset& p = presets[(current + 1) % static_cast<int>(presets.size())];
                     for (const auto& [key, v] : p.settings)
                         services.options.shaderSettings[key] = v;
                     for (const auto& [key, v] : p.engine) {
                         if (key == "shadowQuality")
                             services.options.shadowQuality =
                                 std::clamp(static_cast<int>(std::lround(v)), 0, 4);
                         else if (key == "shadowDistance")
                             services.options.shadowDistance =
                                 std::clamp(static_cast<int>(std::lround(v)), 0, 256);
                         else if (key == "shadowEntities")
                             services.options.shadowEntities = v >= 0.5;
                         else if (key == "bloom")
                             services.options.bloom = std::clamp(static_cast<float>(v), 0.0f, 1.0f);
                     }
                 }});
        }
        if (!list.empty()) {
            m.Header(i18n::TrOr("perlin.shaders.settings.engine", "Rendering"));
            static const char* const kQuality[5] = {"Off", "Low", "Medium", "High", "Ultra"};
            m.Slider("Shadow Quality", kQuality[std::clamp(services.options.shadowQuality, 0, 4)],
                     static_cast<float>(services.options.shadowQuality) / 4.0f, [this](float f) {
                         services.options.shadowQuality =
                             static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 4.0f));
                     });
            m.Slider("Shadow Distance",
                     services.options.shadowDistance == 0 ? std::string("Auto")
                                                          : std::to_string(services.options.shadowDistance),
                     static_cast<float>(services.options.shadowDistance) / 256.0f, [this](float f) {
                         services.options.shadowDistance =
                             static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 64.0f)) * 4;
                     });
            m.Toggle("Mob & Player Shadows", services.options.shadowEntities);
            m.Slider("Bloom",
                     services.options.bloom <= 0.001f ? i18n::TrOr("options.off", "OFF")
                                                      : Percent(services.options.bloom),
                     services.options.bloom, [this](float f) {
                         services.options.bloom = Snap(f, 20.0f);
                     });
        }
        std::string lastGroup;
        for (const ShaderSetting& st : list) {
            if (!st.group.empty() && st.group != lastGroup) {
                lastGroup = st.group;
                m.Header(st.group);
            }
            const double value = settingValue(st);
            if (st.toggle) {
                m.rows.push_back(
                    {st.label,
                     value >= 0.5 ? i18n::TrOr("options.on", "ON") : i18n::TrOr("options.off", "OFF"), -1.0f,
                     [this, id = st.id, value](float, bool click) {
                         if (click)
                             services.options.shaderSettings[id] = value >= 0.5 ? 0.0 : 1.0;
                     }});
                continue;
            }
            char buf[48];
            const long stepIndex = std::lround((value - st.min) / st.step);
            if (!st.labels.empty() && stepIndex >= 0 && stepIndex < static_cast<long>(st.labels.size()))
                std::snprintf(buf, sizeof(buf), "%s", st.labels[static_cast<size_t>(stepIndex)].c_str());
            else
                std::snprintf(buf, sizeof(buf),
                              st.step < 0.095  ? "%.2f"
                              : st.step < 0.95 ? "%.1f"
                                               : "%.0f",
                              value);
            m.Slider(st.label, buf, static_cast<float>((value - st.min) / std::max(1.0e-9, st.max - st.min)),
                     [this, st](float f) {
                         const double raw =
                             st.min + std::clamp(static_cast<double>(f), 0.0, 1.0) * (st.max - st.min);
                         services.options.shaderSettings[st.id] = std::clamp(
                             st.min + std::round((raw - st.min) / st.step) * st.step, st.min, st.max);
                     });
        }
        if (list.empty()) {
            OptRow h{i18n::TrOr("perlin.shaders.settings.none", "This shader pack has no settings"), "",
                     -1.0f, [](float, bool) {}};
            h.header = true;
            m.rows.push_back(h);
        }
    }

}
