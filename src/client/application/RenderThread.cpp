#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/web/WebLoop.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/diagnostics/Benchmark.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "client/systems/diagnostics/SampleProfiler.hpp"
#include "client/screen/PauseNavigation.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/StartupScreen.hpp"
#include "util/Clock.hpp"
#include "util/Env.hpp"
#include "util/FileIo.hpp"
#include "util/GamePerformance.hpp"
#include "util/Log.hpp"
#include "util/PerformancePolicy.hpp"
#include "util/Platform.hpp"
#include "util/Strings.hpp"
#include "util/ThreadPool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif
#ifdef PERLIN_UWP
#include <windows.h>
#include <roapi.h>
#endif

namespace perlin {
    ClientApplication::ClientApplication(LaunchArgs args) : args(std::move(args)) {}

    ClientApplication::~ClientApplication() = default;

    void ClientApplication::renderThreadMain() {
        NameThisThread("perlin-render");
#ifdef PERLIN_UWP
        // std::thread does not initialize the Windows Runtime apartment.
        const HRESULT apartment = RoInitialize(RO_INIT_MULTITHREADED);
        if (FAILED(apartment)) {
            Log("uwp", "render thread apartment failed (HRESULT {})", static_cast<uint32_t>(apartment));
            platform->exitCode = 1;
            platform->isRunning = false;
            return;
        }
        struct Apartment {
            ~Apartment() {
                RoUninitialize();
            }
        } apartmentScope;
        Log("uwp", "render thread apartment ready");
#endif
#ifndef __EMSCRIPTEN__
        performance::CriticalThreadScope performanceScope;
#endif
#ifdef PERLIN_MOBILE
        // Do not initialize native GPU objects while the Activity/scene is
        // suspended or still has a zero-size drawable.
        while (renderRunning && platform->isRunning && !args.headless) {
            int w = 0, h = 0;
            platform->GetFramebufferSize(w, h);
            if (!platform->WindowMinimized() && w > 0 && h > 0 && platform->GetNativeWindowInfo().window)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (!renderRunning || !platform->isRunning)
            return;
#endif
        try {
            if (!renderer->Initialize(*platform, options)) {
                Log("render", "renderer initialisation failed");
#ifdef __EMSCRIPTEN__
                // clang-format off
            EM_ASM({
                if (Module['perlinWebGpuFailure'])
                    Module['perlinWebGpuFailure']('Renderer initialization failed');
            });
                // clang-format on
#endif
                platform->exitCode = 1;
                platform->isRunning = false;
                return;
            }
            initRenderThread();
            platform->OnRendererReady();
            update::StartupComplete();
            Log("render", "render services initialized; entering frame loop");
#ifdef __EMSCRIPTEN__
            RunWebMainLoop(
                [this] {
                    return renderRunning && platform->isRunning ? (frameStep(), true) : false;
                },
                [this] {
                    tearDownRenderThread();
                },
                [this] {
                    const bool exporting = replayStudio.Exporting();
                    const bool minimized = !exporting && platform->WindowMinimized();
                    const bool background = !exporting && !platform->WindowFocused();
                    const int cap =
                        web_detail::FrameCap(modHost.ModFrameLimit(options.EffectiveFpsCap()),
                                             options.backgroundFps, background, minimized, exporting);
                    return web_detail::ChooseSchedule(options.vsync && !exporting, cap,
                                                      loop->webWaitingForGpu, background || minimized);
                });
#else
            while (renderRunning && platform->isRunning)
                frameStep();
            Log("render", "frame loop stopped (render running={}, app running={}, exit code={})",
                renderRunning.load(), platform->isRunning.load(), platform->exitCode.load());
            replayStudio.Finalize();
            tearDownRenderThread();
#endif
        } catch (const gpu::DeviceLost&) {
            platform->exitCode = 3;
            platform->isRunning = false;
            if (renderReady)
                tearDownRenderThread();
        }
    }

    bool ClientApplication::presentStartup(ui::StartupStage stage) {
        if (args.headless || args.hidden || platform->WindowMinimized() || !renderer->FrameSlotReady())
            return false;
        FrameParams params{};
        for (int i = 0; i < 16; i += 5)
            params.view[i] = params.projection[i] = params.viewProjection[i] = params.skyViewProjection[i] =
                1.f;
        params.shadowQuality = options.shadowQuality;
        params.shadowDistance = options.shadowDistance;
        renderer->BeginFrame(params);
        int width = 0, height = 0;
        renderer->FramebufferSize(width, height);
        std::vector<UiVertex> quads;
        quads.reserve(8192);
        const auto pack = [](uint32_t rgb) {
            return 0xff000000u | ((rgb & 0xff) << 16) | (rgb & 0xff00) | (rgb >> 16);
        };
        ui::StartupScreen(width, height, stage, [&](ui::StartupRect r, uint32_t top, uint32_t bottom) {
            const float x = r.x, y = r.y, right = r.x + r.w, low = r.y + r.h;
            quads.push_back({x, y, 0, pack(top), 0, 0});
            quads.push_back({right, y, 0, pack(top), 1, 0});
            quads.push_back({right, low, 0, pack(bottom), 1, 1});
            quads.push_back({x, low, 0, pack(bottom), 0, 1});
        });
        UiDraw draw{};
        draw.premultiplied = false;
        draw.wholeScreen = true;
        if (!quads.empty())
            draw.mesh = renderer->UiCreateFrameQuadMesh(quads.data(), static_cast<uint32_t>(quads.size()));
        if (draw.mesh)
            renderer->UiSubmit(UiLayer::Top, draw);
        renderer->EndFrame();
        return draw.mesh != 0;
    }

    void ClientApplication::initRenderThread() {
        if (args.hidden && !args.headless) {
            renderer->SetForcedSize(1280, 720);
            renderer->SetExportTarget(true);
        }
        const bool showSplash = !args.hidden && !args.headless && titleScreen.active &&
                                !PERLIN_ENV("PERLIN_PREVIEW") && !args.controlPort;
        const auto startup = [&](ui::StartupStage stage) {
            if (showSplash)
                presentStartup(stage);
        };
        startup(ui::StartupStage::Graphics);
        renderReady = true;
        StartSampleProfiler();
        Log("diagnostics",
            "profile={} frame_stats={} profile_views={} vsync={} max_fps={} background_fps={} frame_gen={}",
            frame::Profiler::Get().Enabled(), diagnostics::Profile().statsSeconds,
            diagnostics::Profile().views, options.vsync, options.maxFps, options.backgroundFps,
            options.frameGen);
        levelRenderer = std::make_unique<LevelRenderer>(*renderer, options, *worldWorkers);
        levelRenderer->OnLibrarySwap([samples = options.bedrockSamplesDir](const BlockLibrary* library) {
            auto& assets = ui::UiAssets::Instance();
            std::string root = assets.VanillaRoot();
            if (root.empty()) {
                std::error_code ec;
                const std::string candidate = samples + "/repo/resource_pack";
                if (std::filesystem::exists(candidate + "/textures/ui", ec))
                    root = candidate;
            }
            if (!root.empty())
                assets.Configure(root, library);
        });
        startup(ui::StartupStage::Level);
        handRenderer.Initialize(*renderer);
        startup(ui::StartupStage::Hand);
        entityRenderer.Initialize(*renderer);
        entityRenderer.SetItemRenderer(&handRenderer);
        startup(ui::StartupStage::Entities);
        if (showSplash)
            startupUntil = Clock::now() + std::chrono::milliseconds(1200);

        camera.fov = options.fov;
        camera.nearPlane = 0.05f;
        camera.farPlane = std::max(static_cast<float>(options.renderDistance * 16 * 4),
                                   static_cast<float>(GraphicsSettings::From(options).cloudRange * 16));
        loop = std::make_unique<FrameLoop>(options);
        if (loop->preview) {
            if (const char* show = PERLIN_ENV("PERLIN_PREVIEW_HUD"))
                options.showHud = std::atoi(show) != 0;
            camera.x = 24.0f;
            camera.y = 74.0f;
            camera.z = -22.0f;
            camera.yaw = 100.0f;
            camera.pitch = -6.0f;
            if (const char* c = PERLIN_ENV("PERLIN_PREVIEW_CAM"))
                std::sscanf(c, "%f,%f,%f,%f,%f", &camera.x, &camera.y, &camera.z, &camera.yaw, &camera.pitch);
            if (const char* m = PERLIN_ENV("PERLIN_PREVIEW_PERSPECTIVE"))
                camera.mode = static_cast<PerspectiveMode>(std::atoi(m) % 3);
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_TIME"))
                loop->previewTicks = std::atof(t);
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_SLOT"))
                player.Equipped().selected = std::clamp(std::atoi(t), 0, 8);
            if (PERLIN_ENV("PERLIN_PREVIEW_DEBUG"))
                debugOverlay.state.on = true;
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_CHAT")) {
                std::string all = t;
                size_t from = 0;
                while (from <= all.size()) {
                    size_t bar = all.find('|', from);
                    if (bar == std::string::npos)
                        bar = all.size();
                    chat.AddMessage(all.substr(from, bar - from), UINT64_MAX / 2);
                    from = bar + 1;
                }
            }
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_CHATOPEN")) {
                std::vector<ui::CommandInfo> fake;
                for (const char* n :
                     {"time", "tp", "teleport", "tell", "title", "tag", "tellraw", "gamemode", "give"}) {
                    ui::CommandInfo c;
                    c.name = n;
                    c.overloads.push_back({ui::CommandParam{.name = "target", .values = {}, .target = true},
                                           ui::CommandParam{.name = "mode",
                                                            .values = {"survival", "creative", "adventure"},
                                                            .optional = true}});
                    fake.push_back(std::move(c));
                }
                chat.SetCommands(std::move(fake));
                chat.Open(t, detail::MsNow());
                input.SetTextMode(true);
            }
        }
    }

    void ClientApplication::tearDownRenderThread() {
        startupUntil = {};
        audioDirector.StopMusic();
        audioEngine.Close();
        StopSampleProfiler();
        entityRenderer.Shutdown();
        handRenderer.Shutdown();
        if (hud)
            hud->Shutdown();
        hud.reset();
        levelRenderer.reset();
        renderer->Shutdown();
        renderReady = false;
    }
}
