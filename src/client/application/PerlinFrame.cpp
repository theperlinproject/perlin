#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/application/PerlinFrame.hpp"
#include "client/ui/TenFont.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Log.hpp"
#include "util/FileIo.hpp"
#include "util/JsonValue.hpp"
#include "util/GamePerformance.hpp"
#include "util/PerformancePolicy.hpp"
#include "client/systems/diagnostics/Benchmark.hpp"
#include <filesystem>
#include <algorithm>
#include <cmath>
#include "util/Platform.hpp"
#include <functional>
#include <ctime>
#include <vector>
#include <thread>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif
#ifdef PERLIN_UWP
#include <windows.h>
#include <roapi.h>
#endif

namespace perlin {
    Perlin::Perlin(LaunchArgs args) : args(std::move(args)) {}

    Perlin::~Perlin() = default;

    int Perlin::FrameGenMultiplier() {
        if (options.frameGen == "off" || !renderer || !renderer->CanGenerateFrames())
            return 1;
        const int requested = options.frameGen == "4x" ? 4 : options.frameGen == "3x" ? 3 : 2;
        return fgPacer.RecommendTotal(requested, FrameGenShownCap(),
                                      std::max(0, modHost.ModFrameLimit(options.EffectiveFpsCap())));
    }

    bool Perlin::FrameGenScreenSafe() {
        return !pause.IsOpen() && !inventory.IsOpen() && !death.IsOpen() && !disconnect.IsOpen() &&
               !form.IsOpen() && !screens.IsOpen(screen::Id::Loading) && !screens.IsOpen(screen::Id::Bed) &&
               !screens.IsOpen(screen::Id::Title) && !screens.IsOpen(screen::Id::Credits) &&
               !screens.IsOpen(screen::Id::Asset) && !chat.IsOpen() && !replayStudio.MenuOpen() &&
               !replayStudio.EditorVisible() && !replayStudio.Exporting() && platform->WindowFocused() &&
               !platform->WindowMinimized();
    }

    void Perlin::RenderThreadMain() {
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
            ~Apartment() { RoUninitialize(); }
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
            if (!platform->WindowMinimized() && w > 0 && h > 0 &&
                platform->GetNativeWindowInfo().window)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (!renderRunning || !platform->isRunning)
            return;
#endif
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
        InitRenderThread();
#ifdef PERLIN_UWP
        Log("uwp", "render services initialized; entering frame loop");
#endif
#ifdef __EMSCRIPTEN__
        RunWebMainLoop([this] { return renderRunning && platform->isRunning ? (FrameStep(), true) : false; },
                       [this] { TearDownRenderThread(); },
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
            FrameStep();
        replayStudio.Finalize();
        TearDownRenderThread();
#endif
    }

    void Perlin::InitRenderThread() {
        if (args.hidden && !args.headless) {
            renderer->SetForcedSize(1280, 720);
            renderer->SetExportTarget(true);
        }
        renderReady = true;
        StartSampleProfiler();
        Log("diagnostics",
            "profile={} frame_stats={} profile_views={} vsync={} max_fps={} background_fps={} frame_gen={}",
            frame::Profiler::Get().Enabled(), diagnostics::Profile().statsSeconds,
            diagnostics::Profile().views, options.vsync, options.maxFps, options.backgroundFps,
            options.frameGen);
        levelRenderer = std::make_unique<LevelRenderer>(*renderer, options);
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
        handRenderer.Initialize(*renderer);
        entityRenderer.Initialize(*renderer);
        entityRenderer.SetItemRenderer(&handRenderer);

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
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_SHOT"))
                loop->previewShot = t;
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_WAIT"))
                loop->previewWait = std::atof(t);
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_SWING"))
                handRenderer.ForceSwingProgress(static_cast<float>(std::atof(t)));
            if (const char* t = PERLIN_ENV("PERLIN_PREVIEW_SLOT"))
                previewSlot = std::clamp(std::atoi(t), 0, 8);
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
                chatOpenedAt = Clock::now() - std::chrono::seconds(5);
                input.SetTextMode(true);
            }
        }
    }

    void Perlin::TearDownRenderThread() {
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

    bool Perlin::SyncEmbeddedPause() {
#ifdef PERLIN_SINGLEPLAYER
        if (singleplayerServer) {
            const bool localWorld = inSingleplayer && sessionReady && session &&
                !session->IsReplay() && !session->Transferring() && session->Initialized() &&
                session->GetState() == GameSession::State::InGame;
            const bool paused = localWorld && pause.IsOpen();
            const bool applied = singleplayerServer->SetPaused(paused) && paused;
            if (session)
                session->SetEmbeddedPaused(applied);
            return applied;
        }
#endif
        return false;
    }

    void Perlin::FrameStep() {
#ifdef PERLIN_UWP
        const bool startupTrace = loop->frameCounter == 0;
        if (startupTrace)
            Log("uwp", "first game frame: begin");
#endif
#ifndef __EMSCRIPTEN__
        performance::SyncCriticalThread();
#endif
        if (!PumpBatch())
            return;
#ifdef PERLIN_MOBILE
        // Do not submit GPU work while the OS has suspended the drawable.
        // The SDL event thread and sign-in tasks remain independent.
        if (!args.headless && platform->WindowMinimized()) {
            loop->previous = Clock::now();
            loop->paceDeadline = {};
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            return;
        }
#endif
#ifdef __EMSCRIPTEN__
        // A fence cannot be synchronously waited on from the JS event loop.
        // Yield instead of overwriting an in-flight uniform/upload ring slot.
        const auto webNow = Clock::now();
        const bool exporting = replayStudio.Exporting();
        const bool minimized = !exporting && platform->WindowMinimized();
        const bool background = !exporting && !platform->WindowFocused();
        const int webCap = web_detail::FrameCap(modHost.ModFrameLimit(options.EffectiveFpsCap()),
                                                options.backgroundFps, background, minimized, exporting);
        loop->frameStatsAway = background || minimized;
        if (webCap != loop->webAppliedCap) {
            loop->webAppliedCap = webCap;
            loop->webFrameDeadline = {};
        }
        const bool webCapped = webCap > 0 && webNow + std::chrono::microseconds(250) < loop->webFrameDeadline;
        loop->webWaitingForGpu = !renderer->FrameSlotReady();
        if (loop->webWaitingForGpu || webCapped) {
            if (sessionReady && session && !session->Transferring()) {
                session->Update();
                session->PumpRequests(256);
            }
            platform->PumpFrame();
            return;
        }
        if (webCap > 0) {
            const auto period = std::chrono::microseconds(1000000LL / webCap);
            loop->webFrameDeadline =
                performance::NextFrameDeadline<Clock>(loop->webFrameDeadline, webNow, webNow, period);
        } else
            loop->webFrameDeadline = {};
#endif
        replayStudio.PumpAutomation();
        FrameContext f;
        BeginFrame(f);
        f.localPaused = SyncEmbeddedPause();
        ImportDroppedFiles();
        RestorePlayerCamera();
        {
            frame::ProfileScope p(frame::Profiler::Input);
            UpdateLook(f);
            TrackDamage();
        }
        {
            frame::ProfileScope p(frame::Profiler::Session);
            UpdateSession(f);
            UpdateDiscord();
        }
        {
            frame::ProfileScope p(frame::Profiler::Input);
            UpdateViewSettings(f);
            UpdateChat(f);
            interaction.UpdateGameInput(f, {&loop->previewLevel, &loop->frameEntities, loop->preview});
            view.UpdatePreviewWorld(f);
            view.UpdateThirdPersonDistance(f.live, f.dt);
        }
        {
            frame::ProfileScope p(frame::Profiler::Prep);
            hudScreen.FillFrameHud(f);
            debugOverlay.HandleKeys(f, loop->previewLevel.get());
            debugOverlay.Fill(hudState, f.live, f.live ? &f.live->NetLevel() : loop->previewLevel.get());
            if (PERLIN_ENV("PERLIN_PREVIEW_BORDERS"))
                debugOverlay.state.chunkBorders = true;
            if (PERLIN_ENV("PERLIN_PREVIEW_SUBTITLES")) {
                hudState.subtitles = {{"Cow moos", -1, 1.0f},
                                      {"Footsteps", 0, 0.8f},
                                      {"Zombie groans", 1, 0.5f},
                                      {"Explosion", 1, 0.3f}};
            }
        }
        {
            frame::ProfileScope p(frame::Profiler::Tick);
            gameTick.TickGame(f);
        }
        if (args.benchmarkSeconds > 0 && !benchmarkCliStarted) {
            benchmarkCliStarted = true;
            bench::Settings s;
            s.seconds = args.benchmarkSeconds;
            if (args.benchmarkSeed)
                s.seed = args.benchmarkSeed;
            s.output = args.benchmarkOut;
            if (args.benchmarkWarmup >= 0)
                s.warmupSeconds = args.benchmarkWarmup;
            s.moving = !args.benchmarkStill;
            s.commands = args.benchmarkCommands;
            s.exitWhenDone = true;
            StartBenchmark(std::move(s));
        }
        UpdateBenchmark(f);
        UpdateWorldIcon();

        UpdateCameraEffects();
        view.SampleEyeEnvironment(f);
#ifdef PERLIN_UWP
        if (startupTrace)
            Log("uwp", "first game frame: audio update");
#endif
        audioDirector.Update(f.live, detail::SecondsSince(loop->startedAt, f.frameStart), f.dt);
#ifdef PERLIN_UWP
        if (startupTrace)
            Log("uwp", "first game frame: view preparation");
#endif
        frameParams.PrepareView(f);
        // Never synthesize loading screens, inventories, menus, or unfocused windows.
        const bool frameGenSafe = (f.live || loop->previewLevel) && FrameGenScreenSafe();
        if (!frameGenSafe)
            fgActive = 1;
        frameParams.BuildFrameParams(f);
        f.params.frameGenRequested = frameGenSafe && f.params.frameGenRequested;
        {
            frame::ProfileScope p(frame::Profiler::Prep);
            // Publish new CPU asset snapshots before any frame draw can retain
            // geometry or GPU cache handles from the previous snapshot.
            entityRenderer.PrepareAssets();
        }
#ifdef PERLIN_UWP
        if (startupTrace)
            Log("uwp", "first game frame: scene rendering");
#endif
        levelPass.RenderLevel(f);
        levelPass.HandleLiveScreenshot(f);
        entityPass.RenderEntities(f);
        levelPass.RenderHand(f);
#ifdef PERLIN_UWP
        if (startupTrace)
            Log("uwp", "first game frame: HUD initialization");
#endif
        UpdateHudAndScreens(f);
        // Screens are routed late in the frame; publish their new state now,
        // not a frame later (or after the next movement packet).
        SyncEmbeddedPause();
        UpdateTouch(f);
#ifdef PERLIN_UWP
        if (startupTrace)
            Log("uwp", "first game frame: submit and present");
#endif
        const bool submitted = EndFrame(f);
        loop->previousFrameSubmitted = submitted;
#ifdef PERLIN_UWP
        if (startupTrace)
            Log("uwp", "first game frame: end returned");
#endif
        replayStudio.PublishAutomation();
        if (submitted && benchmark && benchmark->Current().Current() == bench::Phase::Recording &&
            levelRenderer) {
            benchmarkTelemetry.Observe(f.width, f.height, f.params.renderScale,
                                       levelRenderer->EffectiveDistance(),
                                       session && session.get() == f.live ? session->GrantedRadius() : 0,
                                       levelRenderer->UploadedChunks(), levelRenderer->PendingChunkColumns(),
                                       platform->WindowFocused() && !platform->WindowMinimized(),
                                       options.shaderPack.empty() || renderer->JavaPackDrawing());
            const auto work = renderer->LastGpuWork();
            benchmarkTelemetry.gpuCullFrames += work.gpuCull;
            benchmarkTelemetry.occlusionFrames += work.occlusion;
            benchmarkTelemetry.reusedCullFrames += work.reusedCull;
            benchmarkTelemetry.asyncCullFrames += work.asyncCull;
            benchmarkTelemetry.safeModeFrames += work.safeMode;
            benchmarkTelemetry.localIndexFrames += work.localIndices;
            benchmarkTelemetry.lateSkyFrames += work.lateSky;
            benchmarkTelemetry.bloomMaskedFrames += work.bloomMasked;
            benchmarkTelemetry.hizDispatches += work.hizDispatches;
            benchmarkTelemetry.nearFirstFrames += work.nearFirst;
            benchmarkTelemetry.terrainVertexBytes = work.terrainVertexBytes;
            benchmarkTelemetry.terrainIndexBytes = work.terrainIndexBytes;
            benchmarkTelemetry.packedVertexBytes = work.packedVertexBytes;
        }
        RecordFrameStats(submitted);
        PaceFrame(f);
    }

    void Perlin::RecordFrameStats(bool submitted) {
        static const double every = diagnostics::Profile().statsSeconds;
        if (every <= 0.0)
            return;
        struct Stats {
            std::vector<double> frameMs;
            std::chrono::steady_clock::time_point last{}, windowStart{};
            double cpuStart = 0;
            uint64_t rendered = 0, parallelPasses = 0, parallelCommands = 0;
        };
        static Stats st;
        if (submitted && st.last.time_since_epoch().count() != 0) {
            ++st.rendered;
            const auto work = renderer->LastGpuWork();
            st.parallelPasses += work.parallelDrawPasses;
            st.parallelCommands += work.parallelDrawCommands;
        }
        const auto threadCpuMs = performance::CurrentThreadCpuMilliseconds;
        const auto now = std::chrono::steady_clock::now();
        if (st.last.time_since_epoch().count() != 0)
            st.frameMs.push_back(std::chrono::duration<double, std::milli>(now - st.last).count());
        else {
            st.windowStart = now;
            st.cpuStart = threadCpuMs();
        }
        st.last = now;
        const double window = std::chrono::duration<double>(now - st.windowStart).count();
        if (window < every || st.frameMs.size() < 2)
            return;
        std::vector<double> sorted = st.frameMs;
        std::sort(sorted.begin(), sorted.end());
        const auto pct = [&](double q) {
            return sorted[std::min(sorted.size() - 1,
                                   static_cast<size_t>(q * static_cast<double>(sorted.size())))];
        };
        double sum = 0;
        for (double v : sorted)
            sum += v;
        const double cpuNow = threadCpuMs();
        char line[320];
        std::snprintf(line, sizeof(line),
                      "%zu iterations in %.1f s: %.2f loops/s, %.2f submitted frames/s, "
                      "loop ms avg %.2f p50 %.2f p95 %.2f p99 %.2f max %.2f, render thread cpu %.2f ms/loop",
                      sorted.size(), window, static_cast<double>(sorted.size()) / window,
                      static_cast<double>(st.rendered) / window, sum / static_cast<double>(sorted.size()),
                      pct(0.5), pct(0.95), pct(0.99), sorted.back(),
                      (cpuNow - st.cpuStart) / static_cast<double>(sorted.size()));
        Log("framestats", "{} | vsync={} max_fps={} background_fps={} frame_gen={} away={}", line,
            options.vsync, options.maxFps, options.backgroundFps, options.frameGen, loop->frameStatsAway);
        Log("framestats", "dx12_parallel_passes={} recorded_commands={}", st.parallelPasses,
            st.parallelCommands);
        st.rendered = st.parallelPasses = st.parallelCommands = 0;
        st.frameMs.clear();
        st.windowStart = now;
        st.cpuStart = cpuNow;
    }

    void Perlin::BeginFrame(FrameContext& f) {
        auto& frameStart = f.frameStart;
        auto& dt = f.dt;
        auto& zoom = loop->zoom;
        auto& previous = loop->previous;
        auto& startedAt = loop->startedAt;
        auto& frames = loop->frames;
        if (packManager.TakeLevelUnloadPending()) {
            packManager.UnloadServerPacks(true);
        }
#ifdef __EMSCRIPTEN__
        platform->PumpFrame();
#endif
        frameStart = Clock::now();
        if ((frames & 15) == 0)
            i18n::Lang::Get().Configure(ui::UiAssets::Instance().VanillaRoot(), paths::DataDir(),
                                        options.language);

        if (static const char* anyShot = PERLIN_ENV("PERLIN_SHOT"); anyShot) {
            bool& anyShotDone = frameLocals.anyShotDone;
            int& anyShotFrames = frameLocals.anyShotFrames;
            const std::string spec = anyShot;
            const size_t at = spec.rfind('@');
            const double when = at == std::string::npos ? 15.0 : std::atof(spec.c_str() + at + 1);
            if (!anyShotDone && std::chrono::duration<double>(frameStart - startedAt).count() > when) {
                anyShotDone = true;
                renderer->RequestScreenshot(spec.substr(0, at));
            } else if (anyShotDone && ++anyShotFrames > 8) {
                platform->isRunning = false;
            }
        }
        dt = std::chrono::duration<float>(frameStart - previous).count();
        // Rendering may clamp a long frame; the Java 20 Hz timer must see elapsed time.
        f.javaSimulationDt = dt;
        previous = frameStart;
        fgActive = FrameGenMultiplier();
        if (dt <= 0.0f || dt > frame::kMaxFrameDelta)
            dt = frame::kDefaultFrameDelta;

        input.SetPadDeadzone(options.padDeadzone);
        controlBridge.Poll(ControlContext());
        auto& mouseMods = mods::ModManager::Instance();
        inputManager.SetPluginGrab(mouseMods.GrabsMouse(), mouseMods.GrabsKeyboard());
        if (input.Captured() && sessionReady && session &&
            session->GetState() == GameSession::State::InGame && !session->Transferring() &&
            !replayCtl.Playing() && mouseMods.WantsEvent(abi::Event::MouseButton)) {
            inputManager.Poll([&](int button, bool down, float x, float y) {
                abi::EventMouseButton event;
                event.button = button;
                event.down = down;
                event.x = x;
                event.y = y;
                abi::Writer payload;
                payload.write(event);
                return mouseMods.Dispatch(abi::Event::MouseButton, payload, 5.0);
            });
        } else {
            inputManager.Poll();
        }
        if (replayStudio.Exporting())
            replayStudio.ExportPreFrame(frameStart, dt);
        if (replayCtl.Playing())
            camera.mode = PerspectiveMode::FirstPerson;
        else if (inputManager.Pressed(Action::CyclePerspective))
            camera.CycleMode();
        zoom.SetConfig(options.zoom);
        packManager.PollHotReload();
        if (fontsDownloaded.exchange(false))
            ui::UiAssets::Instance().LoadFont(paths::DataDir());
        if (themeFontsDownloaded.exchange(false))
            ui::TenFont::ReloadMissing();
    }

    void Perlin::ImportDroppedFiles() {
        namespace fsys = std::filesystem;
        for (const std::string& dropped : platform->TakeDropped()) {

            if (dropped.starts_with("perlin://")) {
                if (const std::string server = discord::ServerFromUrl(dropped); !server.empty())
                    serverBrowser.JoinServer(server);
                continue;
            }
            std::error_code e;
            const fsys::path src(dropped);
            const std::string ext = str::Lower(src.extension().string());
            if (replayStudio.ImportMedia(dropped))
                continue;
            const bool onShaders = pause.IsOpen() && pause.view == 1 && pause.optionsUi.page == 8;
            const bool onWardrobe = pause.IsOpen() && pause.view == 5 && ext == ".png";
            const bool onMods = pause.IsOpen() && pause.view == 4;
            const bool dropIsCape = str::Lower(src.filename().string()).contains("cape");
            const char* sub = onWardrobe         ? (dropIsCape ? "capes" : "skins")
                              : ext == ".mcpack" ? "texturepacks"
                              : ext == ".wasm" || ext == ".perlinmod" || onMods ? "mods"
                              : onShaders                                       ? "shaderpacks"
                                                                                : "texturepacks";
            if (ext == ".perlinreplay") {
                replayLibrary.Import(dropped);
                continue;
            }
            if (!onWardrobe && ext != ".wasm" && ext != ".zip" && ext != ".mcpack" && ext != ".perlinmod" &&
                !fsys::is_directory(src, e))
                continue;
            fsys::path destDir = fsys::path(paths::DataDir()) / sub;
            if (ext == ".wasm")
                destDir /= src.stem();
            fsys::create_directories(destDir, e);
            fsys::copy(src, destDir / src.filename(),
                       fsys::copy_options::overwrite_existing | fsys::copy_options::recursive, e);
            chat.AddMessage(e ? "Could not add " + src.filename().string()
                              : "Added " + src.filename().string() + " to " + sub,
                            hudAnim.ticks);
            pause.packUi.foundAt = {};
            pause.wardrobe.listedAt = {};
            pause.optionsUi.signature.clear();
        }
    }

    void Perlin::UpdateLook(FrameContext& f) {
        auto& dt = f.dt;
        auto& zoom = loop->zoom;
        if (replayCtl.Playing()) {
            inputManager.SetServerLocks(0);
            zoom.Update(dt, false, 0.0f, {});
            replayStudio.PrepareCameraInput(platform->WindowFocused() && !platform->WindowMinimized());
            return;
        }
        inputManager.SetServerLocks(sessionReady && session &&
                                            session->GetState() == GameSession::State::InGame
                                        ? session->InputLocks()
                                        : 0u);
        const LookDelta look =
            zoom.Update(dt, inputManager.IsDown(Action::Zoom), inputManager.Scroll(), inputManager.Look());
        {
            auto& lookMods = mods::ModManager::Instance();
            bool lookTaken = false;
            if (lookMods.WantsEvent(abi::Event::Look)) {
                abi::EventLook ev;
                ev.dx = look.yaw;
                ev.dy = look.pitch;
                ev.dt = dt;
                const glm::vec3 dir = camera.Direction();
                ev.dirX = dir.x;
                ev.dirY = dir.y;
                ev.dirZ = dir.z;
                const physics::State& ps = player.State();
                ev.vx = ps.vx;
                ev.vy = ps.vy;
                ev.vz = ps.vz;
                ev.keys = (inputManager.IsDown(Action::Forward) ? 1u : 0u) |
                          (inputManager.IsDown(Action::Back) ? 2u : 0u) |
                          (inputManager.IsDown(Action::Left) ? 4u : 0u) |
                          (inputManager.IsDown(Action::Right) ? 8u : 0u) |
                          (inputManager.IsDown(Action::Jump) ? 16u : 0u) |
                          (inputManager.IsDown(Action::Sneak) ? 32u : 0u) |
                          (inputManager.IsDown(Action::Sprint) ? 64u : 0u);
                ev.gliding = player.Gliding() && !ps.onGround && !ps.inWater;
                ev.underwater = view.headUnderwater;
                ev.thirdPerson = camera.mode != PerspectiveMode::FirstPerson;
                ev.onGround = ps.onGround;
                {
                    std::lock_guard lock(modHost.modAdv.mutex);
                    modHost.modAdv.lookTaken = false;
                }
                float& glideLostFor = frameLocals.glideLostFor;
                glideLostFor = ev.gliding ? 0.0f : glideLostFor + dt;
                abi::Writer lw;
                lw.write(ev);
                lookMods.Dispatch(abi::Event::Look, lw, 20.0);
                if (glideLostFor > 0.35f) {
                    std::lock_guard lock(modHost.modAdv.mutex);
                    modHost.modAdv.cameraUntil = {};
                    modHost.modAdv.poseUntil = {};
                    modHost.modAdv.lookTaken = false;
                }
                std::lock_guard lock(modHost.modAdv.mutex);
                if (modHost.modAdv.lookTaken) {
                    lookTaken = true;
                    const glm::dvec3 d = modHost.modAdv.lookDir;
                    camera.yaw = static_cast<float>(glm::degrees(std::atan2(d.z, d.x)));
                    camera.pitch =
                        std::clamp(static_cast<float>(glm::degrees(std::asin(std::clamp(d.y, -1.0, 1.0)))),
                                   -89.9f, 89.9f);
                    modHost.modAdv.lookTaken = false;
                }
            }
            if (!lookTaken) {
                if (modHost.DetachTakesLook())
                    modHost.DetachLook(look.yaw, look.pitch);
                else if (!(sessionReady && session && session->Camera().ApplyLook(look.yaw, look.pitch))) {
                    if (sessionReady && session && session->IsJava())
                        player.JavaLook(camera, look.yaw, look.pitch, options.mouseSensitivity);
                    else
                        camera.Rotate(look.yaw, look.pitch, false);
                }
            }
        }
    }

    void Perlin::RestorePlayerCamera() {
        if (!cameraOverridden)
            return;
        cameraOverridden = false;
        camera.x = cameraPlayerView[0];
        camera.y = cameraPlayerView[1];
        camera.z = cameraPlayerView[2];
        camera.yaw = cameraPlayerView[3];
        camera.pitch = cameraPlayerView[4];
    }

    void Perlin::UpdateCameraEffects() {
        if (replayStudio.UsesEditorCamera()) {
            cameraDetached = false;
            cameraModeForced = false;
            modDetachForced = false;
            camera.mode = PerspectiveMode::FirstPerson;
            return;
        }
        UpdateServerCameraEffects();
        if (cameraDetached)
            return;
        const glm::vec3 eye(camera.x, camera.y, camera.z);
        const float yaw = camera.yaw, pitch = camera.pitch;
        const float fov = camera.fov;
        PerspectiveMode mode = camera.mode;
        bool showSelf = true;
        const auto now = std::chrono::steady_clock::now();
        const float dt = modDetachClock.time_since_epoch().count() == 0
                             ? 0.0f
                             : std::chrono::duration<float>(now - modDetachClock).count();
        modDetachClock = now;
        if (!modHost.DetachCamera(dt, eye, mode, showSelf)) {
            if (modDetachForced) {
                camera.mode = modDetachSavedMode;
                modDetachForced = false;
            }
            return;
        }
        cameraPlayerView[0] = eye.x;
        cameraPlayerView[1] = eye.y;
        cameraPlayerView[2] = eye.z;
        cameraPlayerView[3] = yaw;
        cameraPlayerView[4] = pitch;
        cameraOverridden = true;
        (void)fov;
        if (!modDetachForced) {
            modDetachSavedMode = camera.mode;
            modDetachForced = true;
        }
        camera.mode = mode;
        cameraDetached = true;
        (void)showSelf;
    }

    void Perlin::UpdateServerCameraEffects() {
        cameraDetached = false;
        if (!(sessionReady && session)) {
            if (cameraModeForced) {
                camera.mode = cameraSavedMode;
                cameraModeForced = false;
            }
            return;
        }
        CameraEffects& fx = session->Camera();
        const CameraPose base{glm::vec3(camera.x, camera.y, camera.z), camera.yaw, camera.pitch};
        const auto& state = player.State();
        const glm::vec3 playerCenter(static_cast<float>(state.x),
                                     static_cast<float>(state.y + state.Height(player.Sneaking()) * 0.5),
                                     static_cast<float>(state.z));
        const bool front = camera.mode == PerspectiveMode::ThirdPersonFront;
        const CameraPose renderedBase{camera.EyePosition(), camera.yaw + (front ? 180.0f : 0.0f),
                                      front ? -camera.pitch : camera.pitch};
        const EntityLookup lookup = [this, &base, &playerCenter](int64_t uid, TrackedEntity& out) {
            entity::Entity e;
            if (!session->Entities().FindUnique(uid, e))
                return false;
            const float h = e.boxHeight > 0.0f ? e.boxHeight : 1.8f;
            if (e.isSelf) {
                out.eye = base.position;
                out.center = playerCenter;
                out.yaw = base.yaw;
                out.pitch = base.pitch;
                return true;
            }
            const glm::vec3 feet(static_cast<float>(e.pos.x), static_cast<float>(e.pos.y),
                                 static_cast<float>(e.pos.z));
            out.center = feet + glm::vec3(0.0f, h * 0.5f, 0.0f);
            out.eye = feet + glm::vec3(0.0f, e.isPlayer ? 1.62f : h * 0.9f, 0.0f);
            out.yaw = e.headYaw + 90.0f;
            out.pitch = -e.pitch;
            return true;
        };
        fx.Tick(base, lookup, renderedBase, playerCenter);
        using Kind = CameraEffects::Kind;
        const Kind kind = fx.PresetKind();
        std::optional<PerspectiveMode> wanted;
        if (kind == Kind::FirstPerson)
            wanted = PerspectiveMode::FirstPerson;
        else if (kind == Kind::ThirdPerson)
            wanted = PerspectiveMode::ThirdPersonBack;
        else if (kind == Kind::ThirdPersonFront)
            wanted = PerspectiveMode::ThirdPersonFront;
        std::optional<CameraPose> javaView;
        if (session->IsJava())
            if (auto eid = session->JavaCameraEntity()) {
                TrackedEntity e;
                if (lookup(static_cast<int64_t>(eid), e))
                    javaView = CameraPose{e.eye, e.yaw, e.pitch};
            }
        const bool pose = fx.PoseActive() || javaView.has_value();
        if (pose)
            wanted = PerspectiveMode::FirstPerson;
        if (wanted) {
            if (!cameraModeForced) {
                cameraSavedMode = camera.mode;
                cameraModeForced = true;
            }
            camera.mode = *wanted;
        } else if (cameraModeForced) {
            camera.mode = cameraSavedMode;
            cameraModeForced = false;
        }
        if (pose) {
            cameraPlayerView[0] = camera.x;
            cameraPlayerView[1] = camera.y;
            cameraPlayerView[2] = camera.z;
            cameraPlayerView[3] = camera.yaw;
            cameraPlayerView[4] = camera.pitch;
            cameraOverridden = true;
            const CameraPose p = javaView ? *javaView : fx.Pose();
            camera.x = p.position.x;
            camera.y = p.position.y;
            camera.z = p.position.z;
            camera.yaw = p.yaw;
            camera.pitch = glm::clamp(p.pitch, -90.0f, 90.0f);
            cameraDetached = true;
        }
    }

    void Perlin::TrackDamage() {
        auto& damage = loop->damage;
        auto& lastHurtCount = loop->lastHurtCount;
        auto& lastHurtSerial = loop->lastHurtSerial;
        auto& hurtSession = loop->hurtSession;
        if (sessionReady && session) {
            const uint32_t hurts = session->HurtCount();
            const auto source = session->LatestHurtSource();
            if (hurtSession != session.get()) {
                hurtSession = session.get();
                lastHurtCount = hurts;
                lastHurtSerial = source.serial;
            }
            const auto bearing = [&] {
                if (!source.known)
                    return static_cast<float>(std::rand() % 2) * 180.0f;
                const float javaYaw = camera.yaw - 90.0f;
                return static_cast<float>(std::atan2(source.dz, source.dx) * 57.29577951308232) - javaYaw;
            };
            if (hurts != lastHurtCount) {
                lastHurtCount = hurts;
                lastHurtSerial = source.serial;
                damage.Hurt(bearing());
            } else if (source.serial != lastHurtSerial) {
                lastHurtSerial = source.serial;
                if (source.known)
                    damage.Redirect(bearing());
            }
        } else {
            damage = DamageEffect();
        }
    }

    void Perlin::UpdateSession(FrameContext& f) {
        auto& dt = f.dt;
        auto& width = f.width;
        auto& height = f.height;
        auto& live = f.live;
        auto& previewLevel = loop->previewLevel;
        auto& frameEntities = loop->frameEntities;

        replayStudio.FramebufferSizeEffective(width, height);
        if (width > 0 && height > 0)
            camera.aspect = static_cast<float>(width) / static_cast<float>(height);

        replayStudio.Pump(dt);

        if (connectsInFlight.load() == 0)
            std::erase_if(retiredSessions,
                          [](const std::unique_ptr<GameSession>& s) { return !s->Transferring(); });
        live = sessionReady && session && !session->Transferring() ? session.get() : nullptr;
        if (live) {
            const physics::State& viewerState = player.State();
            live->Entities().SetViewer(live->GetRuntimeId(), {viewerState.x, viewerState.y, viewerState.z});
            if (live->IsJava())
                frameLocals.collisionActors.clear();
            else
                live->Entities().SnapshotCollision(frameLocals.collisionActors);
        } else {
            frameLocals.collisionActors.clear();
            if (frameLocals.collisionActors.capacity() > 512)
                std::vector<entity::CollisionActor>().swap(frameLocals.collisionActors);
            previewEntities.Snapshot(frameEntities);
        }
        modHost.PumpMods(live, live ? &live->NetLevel() : previewLevel.get(), hud.get(), dt);
        if (!live)
            return;
        live->Update();
        live->PumpRequests(256);
        if (f.localPaused) {
            // Drain network/terrain updates without advancing player physics.
            live->Entities().Snapshot(frameEntities);
            return;
        }
        UpdateRiding(*live, frameLocals.collisionActors);
        player.SetToggleModes(options.sprintMode == "toggle", options.sneakMode == "toggle");
        hudState.moveStatus.clear();
        interaction.UpdateEatingAndDrinking(f, *live);
        {
            CameraEffects& cam = live->Camera();
            const int scheme = cam.ControlScheme();
            player.SetCameraControl(scheme, scheme >= 0 ? cam.Pose().yaw : 0.0f);
            if (cam.PoseActive()) {
                const auto pose = cam.Pose();
                const float yaw = glm::radians(pose.yaw), pitch = glm::radians(pose.pitch);
                player.SetCameraView(std::array<float, 3>{std::cos(yaw) * std::cos(pitch), std::sin(pitch),
                                                          std::sin(yaw) * std::cos(pitch)});
            } else {
                player.SetCameraView(std::nullopt);
            }
            if (cam.TakeControlPitchReset())
                player.RequestCameraControlPitchReset();
        }
        if (!replayCtl.Playing()) {
            player.SetFovEffects(options.fovEffects);
            player.Update(*live, inputManager, camera, levelRenderer->Blocks(),
                          live->IsJava() ? f.javaSimulationDt : dt,
                          [&] { interaction.TickCreativeBreaking(*live); });
        }

        live->Entities().Snapshot(frameEntities);
    }

    void Perlin::UpdateRiding(GameSession& live, const std::vector<entity::CollisionActor>& frameEntities) {
        const int64_t rideUid = live.RidingUid();
        std::vector<physics::Box> solid;
        entity::Entity seatVehicle;
        bool seated = false;
        if (rideUid != 0 && live.Entities().FindUnique(rideUid, seatVehicle)) {
            const glm::dvec3 seat = entityRenderer.SeatPosition(seatVehicle);
            player.SetRidePosition(true, seat.x, seat.y, seat.z);
            seated = true;
        }
        {
            bool& wasSeated = frameLocals.wasSeated;
            entity::Entity& lastSeat = frameLocals.lastSeat;
            if (seated) {
                wasSeated = true;
                lastSeat = seatVehicle;
            } else if (wasSeated) {
                wasSeated = false;
                if (lastSeat.type == "minecraft:cushion")
                    player.ModTeleport(lastSeat.pos.x, lastSeat.pos.y + 0.26, lastSeat.pos.z, false);
            }
        }
        if (!seated)
            player.SetRidePosition(false, 0, 0, 0);
        const double feetY = player.State().y;
        std::vector<physics::Box> mobs;
        for (const entity::CollisionActor& e : frameEntities) {
            if (e.runtimeId == live.GetRuntimeId() || (seated && e.uniqueId == rideUid))
                continue;

            if (e.mob) {
                float w = 0.6f, h = 1.8f;
                if (e.boxWidth > 0.0f && e.boxHeight > 0.0f) {
                    w = e.boxWidth;
                    h = e.boxHeight;
                } else
                    entityRenderer.CollisionBoxOf(e.type, w, h);
                const double x = e.pos.x, y = e.pos.y, z = e.pos.z;
                mobs.push_back({x - w * 0.5f, y, z - w * 0.5f, x + w * 0.5f, y + h, z + w * 0.5f});
            }

            const bool fallingBlock = e.fallingBlock;
            if (!e.stackable && !fallingBlock && !e.cushion)
                continue;
            float w = 0.999f, h = 0.249f;
            if (e.boxWidth > 0.0f && e.boxHeight > 0.0f) {
                w = e.boxWidth;
                h = e.boxHeight;
            } else
                entityRenderer.CollisionBoxOf(e.type, w, h);

            const double x = e.pos.x, y = e.pos.y, z = e.pos.z;
            const double top = y + h;
            if (fallingBlock && !e.stackable && top > static_cast<float>(feetY))
                continue;
            solid.push_back({x - w * 0.5f, y, z - w * 0.5f, x + w * 0.5f, top, z + w * 0.5f});
        }
        SetEntityCollisionBoxes(std::move(solid));
        player.SetMobBoxes(std::move(mobs));
    }

    void Perlin::ApplyRendererSwitch() {

        if (options.renderer == notifiedRenderer || pause.optionsUi.drag >= 0)
            return;
        notifiedRenderer = options.renderer;
        options.Save();
        if (options.renderer == runningRenderer)
            chat.AddMessage("Renderer change cancelled", hudAnim.ticks);
        else
            chat.AddMessage("Restart the game to use the new renderer", hudAnim.ticks);
    }

    void Perlin::UpdateViewSettings(FrameContext& f) {
        auto& live = f.live;
        auto& zoom = loop->zoom;
        auto& preview = loop->preview;
        float movementFov = live ? player.FovModifier() : 1.0f;
        if (preview && !live) {
            if (const char* movement = PERLIN_ENV("PERLIN_PREVIEW_FOV_MOVEMENT")) {
                float speed = 0.1f, walk = 0.1f;
                int fly = 0, slowness = -1;
                if (std::sscanf(movement, "%f,%f,%d,%d", &speed, &walk, &fly, &slowness) >= 2)
                    movementFov = JavaMovementFovTarget(speed, walk, fly != 0, -1, false,
                                                        options.fovEffects ? 1.0f : 0.0f);
            }
        }
        const float fluidFov =
            JavaFluidFovFactor(live && (view.headUnderwater || view.headInLava), options.fovEffects);
        camera.fov = zoom.Fov(options.fov * movementFov * fluidFov);
        if (sessionReady && session && !replayStudio.UsesEditorCamera())
            camera.fov = session->Camera().Fov(camera.fov);
        if (const char* g = PERLIN_ENV("PERLIN_GLASS"))
            options.glass = g;
        ApplyRendererSwitch();
        {
            auto& lastTrim = frameLocals.lastTrim;
            const auto nowTrim = std::chrono::steady_clock::now();
            if (nowTrim - lastTrim > std::chrono::seconds(45)) {
                lastTrim = nowTrim;
                tasks.Run([] { TrimMemory(false); });
            }
        }
        levelRenderer->SetBetterGrass(options.betterGrass ? 1 : 0);
        levelRenderer->SetGlassMode(options.glass == "connected"        ? 1
                                    : options.glass == "connectedClear" ? 2
                                    : options.glass == "clear"          ? 3
                                                                        : 0);
        if (live && live->RequestedRadius() != options.renderDistance) {
            live->SetChunkRadius(options.renderDistance);
            live->SetMaxViewDistance(std::max(32, options.renderDistance));
            live->RequestChunkRadiusNow();
        }
        levelRenderer->SetServerRadius(live ? live->GrantedRadius() : 0);
        levelRenderer->ReloadAssetsIfNeeded();
        packManager.PollJavaPack(live);
        packManager.PollJavaServerPack(live);
        ui::McFont::SetJavaMetrics(live && live->IsJava());
    }

    void Perlin::UpdateChat(FrameContext& f) {
        auto& live = f.live;
        auto& preview = loop->preview;
        chat.SetLocalPlayer(live ? std::string_view(live->PlayerName()) : std::string_view{});
        chat.UseServerCompletion(live && live->IsJava());
        if (live && live->IsJava())
            if (auto completion = live->TakeJavaCompletion())
                chat.ApplyServerCompletion(completion->first, std::move(completion->second));
        if (live)
            for (auto& line : live->TakeChat())
                if (line.deleted || !modHost.FilterIncomingChat(line.text)) {
                    if (line.actions.empty() && line.signature.empty())
                        chat.AddMessage(line.text, hudAnim.ticks);
                    else
                        chat.AddRichMessage(std::move(line), hudAnim.ticks);
                }
        modHost.MergePluginCommands(live);
        if (live) {
            if (chat.IsOpen() && Clock::now() - playersAt > std::chrono::seconds(1)) {
                playersAt = Clock::now();
                chat.SetPlayers(live->PlayerNames());
            }
        }
        if ((live || preview) && !replayCtl.Playing()) {
            if (!chat.IsOpen()) {
                if (inputManager.Pressed(Action::Chat) || inputManager.Pressed(Action::Command)) {
                    // Refresh before opening: no stale names from a previous server or one-frame delay.
                    std::vector<std::string> names;
                    if (live)
                        names = live->PlayerNames();
                    chat.SetPlayers(std::move(names));
                    playersAt = Clock::now();
                    chat.Open(inputManager.Pressed(Action::Chat) ? "" : "/", detail::MsNow());
                    chatOpenedAt = Clock::now();
                    input.SetTextMode(true);
                }
            } else {
                auto typed = inputManager.TakeTyped();
                if (Clock::now() - chatOpenedAt < std::chrono::milliseconds(150))
                    typed.erase(std::remove_if(typed.begin(), typed.end(),
                                               [](const InputManager::Typed& t) {
                                                   return t.character &&
                                                          (t.key == 't' || t.key == 'T' || t.key == '/');
                                               }),
                                typed.end());
                const ui::ChatLog::Result r = chat.Type(typed, inputManager.Scroll());
                if (live && !r.completion.empty())
                    live->RequestJavaCompletion(r.completion);
                if (r.send && modHost.InterceptOutgoing(live, r.text)) {
                } else if (r.send) {
                    if (live && r.text[0] == '/')
                        live->SendCommand(r.text.substr(1));
                    else if (live)
                        live->SendChat(r.text);
                    else
                        chat.AddMessage(
                            i18n::Tr("chat.type.text", {i18n::Tr("perlin.chat.preview_player"), r.text}),
                            hudAnim.ticks);
                }
                if (r.close) {
                    chat.Close();
                    input.SetTextMode(false);
                }
            }
        } else if (chat.IsOpen()) {
            chat.Close();
            input.SetTextMode(false);
        }
    }

    // VSync imposes a physical presentation limit. With VSync disabled the
    // requested multiplier may exceed the refresh rate; maxFps limits real frames.
    int Perlin::FrameGenShownCap() const {
        if (!options.vsync)
            return 0;
        const double hz = platform ? platform->DisplayRefreshHz() : 0.0;
        return hz >= 30.0 ? static_cast<int>(std::lround(std::min(hz, 500.0))) : 0;
    }

    bool Perlin::EndFrame(FrameContext& f) {
        auto& frameStart = f.frameStart;
        auto& titleAt = loop->titleAt;
        auto& animationAt = loop->animationAt;
        auto& animationStep = loop->animationStep;
        auto& frames = loop->frames;
        if (inputManager.Pressed(Action::Screenshot))
            TakeScreenshot();
        if (replayStudio.Exporting())
            replayStudio.ExportPostRender();
        controlBridge.Publish(ControlContext());
        bool submitted;
        {
            frame::ProfileScope p(frame::Profiler::EndFrame);
            submitted = renderer->EndFrame();
        }
        bool fgCaptured = false;
        if (submitted && !replayStudio.Exporting()) {
            const auto realEnd = Clock::now();
            const double work = std::chrono::duration<double, std::milli>(realEnd - frameStart).count();
            const int cap = modHost.ModFrameLimit(options.EffectiveFpsCap());
            auto idleUntil = realEnd;
            if (cap > 0) {
                const auto period = std::chrono::microseconds(1000000LL / cap);
                // Use no more idle time than the existing real-frame limiter.
                idleUntil =
                    performance::NextFrameDeadline<Clock>(loop->paceDeadline, frameStart, realEnd, period);
            }
            const bool canGenerate =
                f.params.frameGen > 1 && renderer->CanPresentGenerated() && FrameGenScreenSafe();
            fgCaptured = canGenerate;
            // Where nonblocking timestamp data is available, account for GPU
            // work as well as CPU submission. Never wait on a new GPU query.
            const double gpuMs = renderer->LastGpuMs();
            const double renderCost = std::isfinite(gpuMs) && gpuMs > 0.0 ? std::max(work, gpuMs) : work;
            fgPacer.ObserveGeneratedGpuMs(renderer->TakeGeneratedGpuMs());
            fgPacer.RealFrame(realEnd, canGenerate ? f.params.frameGen : 1, renderCost);
            if (canGenerate)
                fgPacer.Pump(
                    idleUntil,
                    [&](int i, int n, double phase) { return renderer->PresentGenerated(i, n, phase); },
                    [&] { return renderer->GeneratedFrameSlotReady(); });
        }
        if (frame::Profiler::Get().Enabled()) {
            if (const double gpuMs = renderer->LastGpuMs(); gpuMs >= 0)
                frame::Profiler::Get().Add(frame::Profiler::Gpu, gpuMs);
            if (frame::Profiler::Get().FinishFrame(frameStart))
                MeshProfilePrint();
        }

        const auto elapsedAnimationTicks = (frameStart - animationAt) / BlockLibrary::kAnimationTick;
        if (elapsedAnimationTicks > 0) {
            animationAt += elapsedAnimationTicks * BlockLibrary::kAnimationTick;
            animationStep += static_cast<uint64_t>(elapsedAnimationTicks);
            // Keep time advancing in menus, but upload only the current sample when the world returns.
            if (platform::kOs != platform::Os::Android || f.live || loop->previewLevel)
                levelRenderer->TickAnimation(animationStep);
        }

        if (submitted)
            frames++;
        const auto now = Clock::now();
        {
            size_t key = std::hash<std::string>{}(options.shaderPack);
            for (const std::string& pack : options.texturePacks)
                key = key * 31 + std::hash<std::string>{}(pack);
            key = key * 31 + static_cast<size_t>(options.renderDistance);
            key = key * 31 + std::hash<std::string>{}(options.upscaler);
            key = key * 31 + static_cast<size_t>(options.antiAliasing);
            key = key * 31 + static_cast<size_t>(options.renderResolution);
            key = key * 31 + std::hash<std::string>{}(options.dynamicLights);
            key = key * 31 + static_cast<size_t>(options.EffectiveFpsCap());
            key = key * 31 + static_cast<size_t>(options.vsync);
            key = key * 31 + std::hash<std::string>{}(options.renderer);
            key = key * 31 + (renderer ? static_cast<size_t>(renderer->MeshFormatEpoch()) : 0);
            key = key * 31 + (renderer && renderer->JavaShaderPackActive() ? 1 : 0);
            if (key != loop->frameStatsKey) {
                loop->frameStatsKey = key;
                loop->frameMsCount = 0;
                loop->frameMsHead = 0;
                loop->frameStatsSettle = now + std::chrono::seconds(3);
            }
            const bool busy = !sessionReady.load() || (levelRenderer && levelRenderer->AssetsBusy()) ||
                              loop->frameStatsAway;
            if (busy)
                loop->frameStatsSettle = std::max(loop->frameStatsSettle, now + std::chrono::seconds(1));
            const float ms = std::chrono::duration<float, std::milli>(now - loop->lastFrameEnd).count();
            if (submitted)
                loop->lastFrameEnd = now;

            if (submitted && !busy && !replayStudio.Exporting() && now >= loop->frameStatsSettle &&
                ms > 0.0f && ms < 10000.0f) {
                loop->frameMs[loop->frameMsHead] = ms;
                loop->frameMsHead = (loop->frameMsHead + 1) % loop->frameMs.size();
                loop->frameMsCount = std::min(loop->frameMsCount + 1, loop->frameMs.size());
            }
        }
        if (now - titleAt >= frame::kTitleInterval) {
            const double seconds = std::chrono::duration<double>(now - titleAt).count();
            // Only real frames increment frames; successful generated presents are counted separately.
            const uint64_t generatedNow = fgPacer.GeneratedShown();
            const uint64_t generated =
                generatedNow >= titleGeneratedSeen ? generatedNow - titleGeneratedSeen : 0;
            titleGeneratedSeen = generatedNow;
            debugOverlay.state.fps = static_cast<int>(
                (static_cast<double>(frames) + static_cast<double>(generated)) / seconds + 0.5);
            debugOverlay.state.renderedFps = static_cast<int>(frames / seconds + 0.5);
            int low = debugOverlay.state.fps;
            if (loop->frameMsCount >= 120) {
                static thread_local std::vector<float> recent;
                recent.clear();
                float span = 0.0f;
                for (size_t i = 0; i < loop->frameMsCount && span < 20000.0f; i++) {
                    const float ms = loop->frameMs[(loop->frameMsHead + loop->frameMs.size() - 1 - i) %
                                                   loop->frameMs.size()];
                    recent.push_back(ms);
                    span += ms;
                }
                if (recent.size() >= 120) {
                    const double share = static_cast<double>(recent.size()) / 100.0;
                    const size_t whole = static_cast<size_t>(share);
                    const size_t take = std::min(recent.size(), whole + 1);
                    std::partial_sort(recent.begin(), recent.begin() + static_cast<std::ptrdiff_t>(take),
                                      recent.end(), std::greater<float>());
                    double sum = 0.0;
                    for (size_t i = 0; i < whole; i++)
                        sum += 1000.0 / recent[i];
                    const double fraction = share - static_cast<double>(whole);
                    if (take > whole)
                        sum += 1000.0 / recent[whole] * fraction;
                    low = std::min(low, static_cast<int>(sum / share + 0.5));
                }
            }
            debugOverlay.state.lowFps = low;

            if (options.frameGen != "off" && now >= nextFrameGenLog) {
                Log("framegen",
                    "requested={} planned={} supported={} captured={} real_fps={} generated_fps={} total_fps={} real_ms={} generated_ms={} vsync={} real_cap={} busy_skips={} refused_presents={}",
                    options.frameGen, fgActive, renderer->CanGenerateFrames(), fgCaptured,
                    debugOverlay.state.renderedFps, static_cast<int>(generated / seconds + 0.5),
                    debugOverlay.state.fps, fgPacer.WorkMs(), fgPacer.PredictedGeneratedMs(), options.vsync,
                    modHost.ModFrameLimit(options.EffectiveFpsCap()), fgPacer.BusySkips(),
                    fgPacer.RefusedPresents());
                nextFrameGenLog = now + std::chrono::seconds(5);
            }
            titleAt = now;
            frames = 0;
        }
        return submitted;
    }

    bool Perlin::PumpBatch() {
        const auto stop = [this](int code, const std::string& message) {
            Log("batch", "{}", message);
            platform->exitCode = code;
            platform->isRunning = false;
            return false;
        };
        if (!batchStarted) {
            batchStarted = true;
            batchStart = Clock::now();
            if (!args.replayPath.empty()) {
                std::string error;
                if (!replayStudio.OpenAutomationReplay(args.replayPath, error))
                    return stop(1, error);
                if (args.exportRequested) {
                    replay::ExportConfig cfg;
                    if (!args.exportConfig.empty()) {
                        std::string text;
                        json::Value value;
                        if (!file::Read(args.exportConfig, text) || !json::Value::Parse(text, value, error) ||
                            !value.IsObject())
                            return stop(2, "Cannot read export settings: " + args.exportConfig + " " + error);
                        if (const auto* format = value.Find("container");
                            format && (!format->IsString() || !replay::ffmpeg::FindContainer(format->string)))
                            return stop(2, "Unknown export container");
                        cfg = replay::ExportConfig::FromJson(text);
                    }
                    if (!replayStudio.StartAutomationExport(cfg, false, error))
                        return stop(1, error);
                }
                replayStudio.PublishAutomation();
            }
        }
        if (args.headlessTimeout > 0 &&
            std::chrono::duration<double>(Clock::now() - batchStart).count() >= args.headlessTimeout)
            return stop(124, "Headless timeout expired");
        if (args.exportRequested && !batchExportReported) {
            const auto s = replayStudio.AutomationState();
            if (s.exportState == abi::ReplayExportState::Succeeded) {
                batchExportReported = true;
                if (!args.keepRunning)
                    return stop(0, "Export complete: " + s.exportPath);
                Log("batch", "Export complete: {}", s.exportPath);
            } else if (s.exportState == abi::ReplayExportState::Failed ||
                       s.exportState == abi::ReplayExportState::Cancelled) {
                return stop(1, "Export failed or cancelled: " + s.exportError);
            }
        }
        return true;
    }

    void Perlin::PaceFrame(FrameContext& f) {
        auto& frameStart = f.frameStart;
        auto& appliedVsync = loop->appliedVsync;
#ifndef __EMSCRIPTEN__
        if (!args.headless) {
            int& appliedFullscreen = frameLocals.appliedFullscreen;
            Clock::time_point& fullscreenSettle = frameLocals.fullscreenSettle;
            if (inputManager.Pressed(Action::Fullscreen)) {
                options.fullscreen = !options.fullscreen;
                options.Save();
            }
            const bool windowFullscreen = platform->IsFullscreen();
            const auto fsNow = Clock::now();
            const auto selectedMode = display::Normalize(options.fullscreenMode);
            const bool fullscreenChanged =
                appliedFullscreen < 0 || static_cast<bool>(appliedFullscreen) != options.fullscreen;
            const bool modeChanged = frameLocals.appliedFullscreenMode != selectedMode;
            // The options screen updates its preview during a drag. Switch the real display
            // only after releasing the slider, so intermediate modes cannot resize the UI.
            const bool dragging = pause.IsOpen() && pause.optionsUi.drag >= 0;
            if (fullscreenChanged || (modeChanged && !dragging)) {
                if (windowFullscreen != options.fullscreen || options.fullscreen)
                    platform->SetFullscreen(options.fullscreen, selectedMode);
                appliedFullscreen = options.fullscreen;
                frameLocals.appliedFullscreenMode = selectedMode;
                fullscreenSettle = fsNow + std::chrono::milliseconds(1500);
            } else if (fsNow >= fullscreenSettle && windowFullscreen != options.fullscreen) {
                options.fullscreen = windowFullscreen;
                appliedFullscreen = windowFullscreen;
                options.Save();
            }
        }
        const bool wantVsync = !args.headless && options.vsync && !replayStudio.Exporting();
        if (appliedVsync != wantVsync) {
            appliedVsync = wantVsync;
            renderer->SetVsync(appliedVsync);
        }
        {
            const auto away = [&] {
                if (args.headless)
                    return false;
#if defined(_WIN32) && !defined(PERLIN_UWP)
                return ProcessInBackground();
#elif defined(PERLIN_MOBILE)
                return false;
#else
                return !platform->WindowFocused();
#endif
            };
            const bool background = !replayStudio.Exporting() && away();
            const bool minimized = !replayStudio.Exporting() && platform->WindowMinimized();
            Clock::time_point& minimizedSince = frameLocals.minimizedSince;
            bool& trimmed = frameLocals.trimmed;
            if (!minimized) {
                minimizedSince = {};
                trimmed = false;
            } else if (minimizedSince == Clock::time_point{}) {
                minimizedSince = frameStart;
            } else if (!trimmed && frameStart - minimizedSince > std::chrono::seconds(5)) {
                trimmed = true;
                tasks.Run([] { TrimMemory(true); });
            }
            loop->frameStatsAway = background || minimized;
            const int cap = minimized ? 5 : background ? options.backgroundFps : 0;
            if (cap > 0) {
                const auto target = frameStart + std::chrono::microseconds(1000000 / cap);
                while (Clock::now() < target && away())
                    std::this_thread::sleep_until(
                        std::min(target, Clock::now() + std::chrono::milliseconds(5)));
            }
        }
        const int baseCap = options.EffectiveFpsCap();
        // Unlimited is uncapped on mobile too. Previously, mobile silently
        // replaced Unlimited with the display rate (or 60 when undetected).
        // VSync presentation and explicit user caps remain separate.
        const int fpsCap = modHost.ModFrameLimit(baseCap);
        if (fpsCap > 0 && !replayStudio.Exporting()) {
            const auto period = std::chrono::microseconds(1000000LL / fpsCap);
            auto& deadline = loop->paceDeadline;
            const auto now = Clock::now();
            deadline = performance::NextFrameDeadline<Clock>(deadline, frameStart, now, period);
            FrameGenPacer::SleepUntil(deadline);
        } else {
            loop->paceDeadline = Clock::now();
        }
#endif
    }
}
