#include "client/application/ClientApplication.hpp"
#include "client/features/mods/ModTiming.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/web/WebLoop.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/input/TouchControls.hpp"
#include "client/screen/PauseNavigation.hpp"
#include "client/systems/player/DamageEffect.hpp"
#include "client/systems/player/InteractionRules.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/resources/BedrockSamples.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/StartupScreen.hpp"
#include "client/ui/TenFont.hpp"
#include "util/Clock.hpp"
#include "util/Env.hpp"
#include "util/FileIo.hpp"
#include "util/GamePerformance.hpp"
#include "client/systems/renderer/gpu/device/FrameLatency.hpp"
#include "util/Log.hpp"
#include "util/Paths.hpp"
#include "util/PerformancePolicy.hpp"
#include "util/Strings.hpp"

#include "network/java/JavaTextures.hpp"
#include <chrono>
#include <cstdlib>
#include <string>
#include <utility>

#ifdef __ANDROID__
#include "client/systems/diagnostics/AndroidFrameTimes.hpp"
#endif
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

namespace perlin {
    bool ClientApplication::syncEmbeddedPause() {
#ifdef PERLIN_SINGLEPLAYER
        GameSession* live = OwnedSession();
        const bool localWorld = inSingleplayer && live && !live->Observers().replayMode &&
                                live->Loading().Initialized() && live->Connection().InGame();
        if (!localWorld)
            pluginPauseUntil = {};
        const bool paused =
            localWorld && (loop->suspended || pause.IsOpen() || Clock::now() < pluginPauseUntil);
        const bool applied = singleplayerServer.SetPaused(paused) && paused;
        if (live)
            live->World().SetEmbeddedPaused(applied);
        mods::SharedOverrideClock().SetPaused(applied || replayStudio.Exporting(), Clock::now());
        audioEngine.HoldWorld(applied);
        return applied;
#else
        mods::SharedOverrideClock().SetPaused(replayStudio.Exporting(), Clock::now());
        return false;
#endif
    }

    void ClientApplication::frameStep() {
#ifndef __EMSCRIPTEN__
        performance::SyncCriticalThread();
#endif
        if (startupUntil != TimePoint{}) {
            if (Clock::now() < startupUntil && !platform->WindowMinimized() && !input.IsMouseDown(0)) {
                if (presentStartup(ui::StartupStage::Ready))
                    startupUntil = Clock::now();
#ifdef __EMSCRIPTEN__
                platform->PumpFrame();
#else
                // Native platforms already pump window events on the main thread.
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
#endif
                loop->previous = Clock::now();
                return;
            }
            startupUntil = {};
        }
#if defined(_WIN32) || defined(PERLIN_UWP)
        const bool startupTrace = loop->frameCounter == 0;
        if (startupTrace)
            Log("render", "first game frame: begin");
#endif
        gpu::FrameLatency::StartSimulation();
        if (!pumpBatch())
            return;
#ifdef PERLIN_MOBILE
        // Do not submit GPU work while the OS has suspended the drawable.
        // The SDL event thread and sign-in tasks remain independent.
        if (!args.headless && platform->WindowMinimized()) {
            // Phones often kill a suspended app without another call.
            if (!std::exchange(loop->suspended, true)) {
                syncEmbeddedPause();
                renderer->SavePipelineCache();
            }
            loop->previous = Clock::now();
            loop->paceDeadline = {};
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            return;
        }
        loop->suspended = false;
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
            if (GameSession* live = OwnedSession()) {
                live->Update();
                live->RequestChunks(256);
                live->FlushPackets();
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
        if (replayStudio.ReportSavedRecordings() && titleScreen.active &&
            title.page == ui::TitlePage::Replays)
            replayLibrary.Refresh();
        FrameContext f;
        f.frameWorkers = workers.get();
        beginFrame(f);
        f.localPaused = syncEmbeddedPause();
        if (replayStudio.Exporting())
            mods::SharedOverrideClock().Step(
                std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(f.dt)));
        if (f.localPaused)
            loop->pausedSeconds += f.dt;
        f.gameSeconds =
            std::chrono::duration<double>(f.frameStart - loop->startedAt).count() - loop->pausedSeconds;
        importDroppedFiles();
        restorePlayerCamera();
        {
            frame::ProfileScope p(frame::Profiler::Input);
            updateLook(f);
            trackDamage();
        }
        {
            frame::ProfileScope p(frame::Profiler::Session);
            updateSession(f);
            updateDiscord();
        }
        {
            frame::ProfileScope p(frame::Profiler::Input);
            updateViewSettings(f);
            updateChat(f);
            interaction.UpdateGameInput(f, {&loop->previewLevel, &loop->frameEntities, loop->preview,
                                            replayStudio.Seeking(), replayStudio.ActorFrameDelta()});
            view.UpdateWorldTime(f, *loop);
            previewScene.update(f, stage());
            view.UpdateThirdPersonDistance(f.live, *levelRenderer, f.dt);
        }
        {
            frame::ProfileScope p(frame::Profiler::Prep);
            hudScreen.FillFrameHud(f);
            debugOverlay.HandleKeys(f, loop->previewLevel.get());
            debugOverlay.ShowSwitcher(hudState);
            // Chat and other non-covering screens also take precedence over F3.
            hudState.debug = false;
            if (debugOverlay.state.on && !screens.AnyOpen() && !worldCovered() &&
                !pause.optionsUi.touchEditing && !replayStudio.EditorVisible())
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
            gameTick.TickGame(f, *loop);
            hudPartial = f.partial;
            if (f.live)
                f.live->FlushPackets();
        }
        if (queuedBenchmark) {
            auto request = std::move(*queuedBenchmark);
            queuedBenchmark.reset();
            if (!session && !benchmark)
                startBenchmark(std::move(request));
        }
        if (!benchmarkCliStarted) {
            benchmarkCliStarted = true;
            const auto scene = bench::SceneFromEnvironment();
            if (!scene.error.empty()) {
                Log("benchmark", "{}", scene.error);
                platform->isRunning = false;
                return;
            }
            if (scene.id != bench::Scene::None) {
                bench::Settings s;
                s.scene = scene.id;
                s.sceneActors = scene.actors;
                s.requestedDistance = scene.distance;
                s.warmupSeconds = scene.warmup;
                s.seconds = scene.seconds;
                s.seed = scene.seed;
                s.output = scene.output;
                s.exitWhenDone = true;
                startBenchmark(std::move(s));
            } else if (args.benchmarkSeconds > 0) {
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
                startBenchmark(std::move(s));
            }
        }
        updateBenchmark(f);
        const bool captureIcon = f.live && updateWorldIcon();

        updateCameraEffects(f);
        updateSleepingCamera(f);
        f.cameraDetached = cameraDetached;
        if (f.live && f.live->gameEdition() == SessionEdition::Java) {
            f.live->Connection().capeProvider.store(
                static_cast<int>(java::ParseCapeProvider(options.javaCapeProvider)));
        }
        view.SampleEyeEnvironment(f, stage(), options.BedrockRendering());
#if defined(_WIN32) || defined(PERLIN_UWP)
        if (startupTrace)
            Log("render", "first game frame: audio update");
#endif
        {
            frame::ProfileScope profile(frame::Profiler::Audio);
            audioDirector.Update(f.live, detail::SecondsSince(loop->startedAt, f.frameStart), f.dt,
                                 options.sound.muteUnfocused && !platform->WindowFocused() &&
                                     !replayStudio.Exporting());
            audioDirector.FillSubtitles(hudState);
        }
#if defined(_WIN32) || defined(PERLIN_UWP)
        if (startupTrace)
            Log("render", "first game frame: view preparation");
#endif
        handRenderer.SetBedrockRendering(options.BedrockRendering());
        uiAssets.SetBedrockRendering(options.BedrockRendering());
        {
            frame::ProfileScope p(frame::Profiler::Prep);
            frameParams.PrepareView(f, stage());
        }
        // Never synthesize loading screens, inventories, menus, or unfocused windows.
        const bool holdPicture = holdsPicture();
        const bool frameGenSafe = (f.live || loop->previewLevel) && frameGenScreenSafe() && !holdPicture;
        if (!frameGenSafe)
            fgActive = 1;
        const bool screenshot = pendingWorldScreenshot && f.live && !holdPicture && !worldCovered();
        if (screenshot)
            pendingWorldScreenshot = false;
        f.worldCapture = screenshot || captureIcon;
        frameParams.BuildFrameParams(
            f, stage(),
            {.frameGen = fgActive,
             .thermal = gameSignals.thermal,
             .menuScale = !f.worldCapture && pause.IsOpen() && hud ? std::max(1, hud->OverlayScale()) : 0});
        f.params.holdPicture = holdPicture;
        const bool recording = benchmark && benchmark->Current().Current() == bench::Phase::Recording;
        f.params.measureFrameStages = recording;
#ifdef __ANDROID__
        // Reuse the renderer's nonblocking stage timers while F3 is visible.
        const bool timeAndroid = !benchmark && f.live && hudState.debug && !loop->frameStatsAway;
        f.params.measureFrameStages |= timeAndroid;
#endif
        f.params.frameGenRequested = frameGenSafe && f.params.frameGenRequested && renderer &&
                                     renderer->CanGenerateFrames() &&
                                     fgPacer.CaptureHistory(f.params.frameGen);
        {
            frame::ProfileScope p(frame::Profiler::Prep);
            // Publish new CPU asset snapshots before any frame draw can retain
            // geometry or GPU cache handles from the previous snapshot.
            entityRenderer.PrepareAssets();
        }
#if defined(_WIN32) || defined(PERLIN_UWP)
        if (startupTrace)
            Log("render", "first game frame: scene rendering");
#endif
        const bool migrating = !switchingRenderer.empty() && renderer->RendererSwitchPending();
        levelPass.RenderLevel(f, stage());
        if (migrating && !renderer->RendererSwitchPending()) {
            // Don't replay accumulated look and wheel motion in the new
            // renderer. Preserve button releases, text and held keys.
            input.DropLook();
            input.TakeWheel();
            loop->paceDeadline = {};
        }
        if (previewScene.capture(f, stage()))
            platform->isRunning = false;
        const bool showsSelf =
            f.live || (loop->previewLevel && (camera.mode != PerspectiveMode::FirstPerson ||
                                              f.cameraDetached || f.preview.showSelf));
        if (showsSelf && !uiAssets.VanillaRoot().empty())
            localPlayerView.update(f, interaction.selfSwing, dollSelf);
        const auto entityStart = f.params.measureFrameStages ? Clock::now() : Clock::time_point{};
        entityPass.RenderEntities(f, stage());
        const double entityMs =
            f.params.measureFrameStages
                ? std::chrono::duration<double, std::milli>(Clock::now() - entityStart).count()
                : 0;
        levelPass.RenderHand(f, stage(), death.IsOpen());
        levelPass.RenderFire(f, stage());
#if defined(_WIN32) || defined(PERLIN_UWP)
        if (startupTrace)
            Log("render", "first game frame: HUD initialization");
#endif
        const auto hudStart = f.params.measureFrameStages ? Clock::now() : Clock::time_point{};
        benchmarkModGfxMs = 0;
        const auto gfxBefore = modHost.SubmittedGfxRanges();
        if (captureIcon)
            requestWorldIcon();
        if (screenshot)
            captureScreenshotPng(true);
        updateHudAndScreens(f);
        // Screens are routed late in the frame; publish their new state now,
        // not a frame later (or after the next movement packet).
        syncEmbeddedPause();
        updateTouch(f);
        using Millis = std::chrono::duration<double, std::milli>;
        const double hudMs = f.params.measureFrameStages ? Millis(Clock::now() - hudStart).count() : 0;
#if defined(_WIN32) || defined(PERLIN_UWP)
        if (startupTrace)
            Log("render", "first game frame: submit and present");
#endif
        const bool submitted = endFrame(f);
        const double frameToPresentMs =
            recording && submitted ? Millis(Clock::now() - f.frameStart).count() : 0;
        loop->previousFrameSubmitted = submitted;
#ifdef __ANDROID__
        static thread_local diagnostics::AndroidFrameTimes timings;
        static thread_local Clock::time_point reportAt;
        if (!timeAndroid) {
            if (timings.count)
                timings = {};
        } else if (submitted) {
            if (!timings.count)
                reportAt = f.frameStart + std::chrono::seconds(10);
            const auto now = Clock::now();
            const auto work = renderer->LastGpuWork();
            timings.Add({Millis(now - f.frameStart).count(), work.beginAcquireMs, work.selectionMs, entityMs,
                         hudMs, work.submitMs, work.presentMs});
            if (now >= reportAt) {
                const auto report = timings.Report();
                Log("frame-stages", "{}", report.data());
                timings = {};
            }
        }
#endif
#if defined(_WIN32) || defined(PERLIN_UWP)
        if (startupTrace)
            Log("render", "first game frame: end returned (submitted={})", submitted);
#endif
        replayStudio.PublishAutomation();
        const bool measure = submitted && recording && levelRenderer;
        if (measure) {
            benchmarkTelemetry.hudVisibleFrames += hudState.visible;
            benchmarkTelemetry.hudScreensMs += hudMs;
            const auto ranges = modHost.SubmittedGfxRanges() - gfxBefore;
            benchmarkTelemetry.modGfxFrames += ranges != 0;
            benchmarkTelemetry.modGfxRanges += ranges;
            benchmarkTelemetry.ObserveCamera(f.params.cameraPosition);
            benchmarkTelemetry.Observe(
                f.width, f.height, f.params.renderScale, levelRenderer->EffectiveDistance(),
                f.live && f.live == session.get() ? f.live->Loading().GrantedRadius() : 0,
                levelRenderer->UploadedChunks(), levelRenderer->PendingChunkColumns(),
                platform->WindowFocused() && !platform->WindowMinimized(),
                options.shaderPack.empty() || renderer->JavaPackDrawing());
            if (!f.sceneActors.empty()) {
                benchmarkTelemetry.scenePeakConsidered =
                    std::max(benchmarkTelemetry.scenePeakConsidered, f.sceneConsidered);
                benchmarkTelemetry.scenePeakDrawn = std::max(benchmarkTelemetry.scenePeakDrawn, f.sceneDrawn);
                benchmarkTelemetry.sceneDrawn += f.sceneDrawn;
                benchmarkTelemetry.sceneEmptyFrames += f.sceneDrawn == 0;
            }
            const auto work = renderer->LastGpuWork();
            benchmarkTelemetry.deviceBeginMs += work.deviceBeginMs;
            benchmarkTelemetry.imageAcquireMs += work.imageAcquireMs;
            benchmarkTelemetry.modGfxMs += benchmarkModGfxMs;
            benchmarkTelemetry.beginAcquireMs += work.beginAcquireMs;
            benchmarkTelemetry.selectionMs += work.selectionMs;
            benchmarkTelemetry.submitMs += work.submitMs;
            benchmarkTelemetry.presentMs += work.presentMs;
            benchmarkTelemetry.entityMs += entityMs;
            const double gpuMs = renderer->LastGpuMs();
            if (gpuMs > 0 && std::isfinite(gpuMs)) {
                benchmarkTelemetry.gpuMs += gpuMs;
                ++benchmarkTelemetry.gpuSamples;
            }
            benchmarkTelemetry.gpuCullFrames += work.gpuCull;
            benchmarkTelemetry.occlusionFrames += work.occlusion;
            benchmarkTelemetry.reusedCullFrames += work.reusedCull;
            if (work.replayedTerrain) {
                ++benchmarkTelemetry.replayedTerrainFrames;
                benchmarkTelemetry.replayFrameMs += frameToPresentMs;
            } else {
                ++benchmarkTelemetry.nonReplayFrames;
                benchmarkTelemetry.nonReplayFrameMs += frameToPresentMs;
            }
            benchmarkTelemetry.asyncCullFrames += work.asyncCull;
            benchmarkTelemetry.safeModeFrames += work.safeMode;
            benchmarkTelemetry.localIndexFrames += work.localIndices;
            benchmarkTelemetry.lateSkyFrames += work.lateSky;
            benchmarkTelemetry.bloomMaskedFrames += work.bloomMasked;
            benchmarkTelemetry.hizDispatches += work.hizDispatches;
            benchmarkTelemetry.pairedHizFrames += work.pairedHiz;
            benchmarkTelemetry.nearFirstFrames += work.nearFirst;
            benchmarkTelemetry.terrainVertexBytes = work.terrainVertexBytes;
            benchmarkTelemetry.terrainIndexBytes = work.terrainIndexBytes;
            benchmarkTelemetry.packedVertexBytes = work.packedVertexBytes;
        }
        recordFrameStats(submitted);
        recordPerfLine(f, submitted);
        logReportSystem();
        updateReports();
        const auto paceStart = measure ? Clock::now() : Clock::time_point{};
        paceFrame(f);
        if (measure)
            benchmarkTelemetry.pacingMs +=
                std::chrono::duration<double, std::milli>(Clock::now() - paceStart).count();
    }

    void ClientApplication::beginFrame(FrameContext& f) {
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
        auto sampleTime = frameStart;
#ifndef __EMSCRIPTEN__
        if (!args.headless && !replayStudio.Exporting()) {
            renderer->WaitForInputSlot();
            // Charge the wait to this frame, but integrate motion between input samples.
            sampleTime = Clock::now();
        }
#endif
        dt = std::chrono::duration<float>(sampleTime - previous).count();
        // Rendering may clamp a long frame; the Java 20 Hz timer must see elapsed time.
        f.javaSimulationDt = dt;
        previous = sampleTime;
        fgActive = frameGenMultiplier();
        if (dt <= 0.0f || dt > frame::kMaxFrameDelta)
            dt = frame::kDefaultFrameDelta;

        input.SetPadDeadzone(options.padDeadzone);
        input.SetHidePadCursor(options.padHideCursor);
        input.SetPadCursorSensitivity(options.padCursorSensitivity);
        if (hud)
            input.SetGuiUnit(hud->Unit());
        controlBridge.Poll(ControlContext());
        auto& mouseMods = mods::ModManager::Instance();
        inputManager.SetPluginGrab(mouseMods.GrabsMouse(), mouseMods.GrabsKeyboard());
        const GameSession* live = OwnedSession();
        int windowWidth = 0, windowHeight = 0;
        platform->GetFramebufferSize(windowWidth, windowHeight);
        inputManager.SetLookRules(static_cast<float>(windowWidth), live && live->Rules().turnsInDouble);
        if (input.Captured() && live && live->Connection().InGame() && !replayCtl.Playing() &&
            mouseMods.WantsEvent(abi::Event::MouseButton)) {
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
        } else if (notifications.dismiss.serial && (!input.Captured() || input.TextMode() ||
                                                    input.FreeCursor() || screens.AnyCoveringOpen())) {
            inputManager.Poll({}, [&](float x, float y) {
                return notifications.DismissAt(x, y);
            });
        } else {
            inputManager.Poll();
        }
        if (replayStudio.Exporting())
            replayStudio.ExportPreFrame(frameStart, dt);
        if (replayCtl.Playing())
            camera.mode = replayStudio.Perspective();
        else if (inputManager.Pressed(Action::CyclePerspective))
            camera.CycleMode();
        zoom.SetConfig(options.zoom);
        packManager.PollHotReload();
        packManager.PollPlayerPacks();
        if (samplesWorker) {
            const bool idleMenu = !session && titleScreen.active && !titleScreen.options &&
                                  !replayCtl.Playing() && !replayStudio.EditorVisible() &&
                                  !replayStudio.Exporting() && !pause.optionsUi.touchEditing;
            BedrockSamples::TickRefresh(options.bedrockSamplesDir, idleMenu, *samplesWorker);
        }
        if (fontsDownloaded.exchange(false)) {
            auto& assets = ui::UiAssets::Instance();
            assets.ClearItemCache();
            assets.LoadFont(paths::DataDir());
        }
        if (themeFontsDownloaded.exchange(false))
            ui::TenFont::ReloadMissing();
    }
}
