#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/diagnostics/MemoryTrim.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "util/Clock.hpp"
#include "util/GamePerformance.hpp"
#include "util/Log.hpp"
#include "util/PerformancePolicy.hpp"

#include <chrono>
#include <string>

#ifdef __ANDROID__
#include "util/AndroidFramePacing.hpp"
#endif
#include <filesystem>
#include <algorithm>
#include <cmath>
#include "util/Platform.hpp"
#ifdef __APPLE__
#include "client/systems/renderer/gpu/device/MetalPresentation.hpp"
#endif
#include <functional>
#include <ctime>
#include <vector>
#include <thread>

namespace perlin {
    int ClientApplication::effectiveFrameLimit() {
        return modHost.ModFrameLimit(options.EffectiveFpsCap());
    }

    int ClientApplication::frameGenMultiplier() {
        if (gameSignals.Battery())
            return 1;
        if (options.frameGen == "off" || !renderer || !renderer->CanGenerateFrames())
            return 1;
        const int requested = options.frameGen == "4x" ? 4 : options.frameGen == "3x" ? 3 : 2;
        return fgPacer.RecommendTotal(requested, frameGenShownCap(), std::max(0, effectiveFrameLimit()));
    }

    bool ClientApplication::frameGenScreenSafe() {
        return !pause.IsOpen() && !inventory.IsOpen() && !death.IsOpen() && !disconnect.IsOpen() &&
               !form.IsOpen() && !emoteScreen.IsOpen() && !screens.IsOpen(screen::Id::Loading) &&
               !screens.IsOpen(screen::Id::Bed) && !screens.IsOpen(screen::Id::Title) &&
               !screens.IsOpen(screen::Id::Credits) && !screens.IsOpen(screen::Id::Asset) && !chat.IsOpen() &&
               !replayStudio.MenuOpen() && !replayStudio.EditorVisible() && !replayStudio.Exporting() &&
               platform->WindowFocused() && !platform->WindowMinimized();
    }

    // VSync imposes a physical presentation limit. With VSync disabled the
    // requested multiplier may exceed the refresh rate; maxFps limits real frames.
    int ClientApplication::frameGenShownCap() const {
        if (!options.vsync)
            return 0;
        const double hz = platform ? platform->DisplayRefreshHz() : 0.0;
        return hz >= 30.0 ? static_cast<int>(std::lround(std::min(hz, 500.0))) : 0;
    }

    bool ClientApplication::endFrame(FrameContext& f) {
        auto& frameStart = f.frameStart;
        auto& titleAt = loop->titleAt;
        auto& animationAt = loop->animationAt;
        auto& animationStep = loop->animationStep;
        auto& frames = loop->frames;
        if (inputManager.Pressed(Action::Screenshot))
            takeScreenshot();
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
            const int cap = effectiveFrameLimit();
            auto idleUntil = realEnd;
            if (cap > 0) {
                const auto period = std::chrono::microseconds(1000000LL / cap);
                // Use no more idle time than the existing real-frame limiter.
                idleUntil =
                    performance::NextFrameDeadline<Clock>(loop->paceDeadline, frameStart, realEnd, period);
            }
            const bool canGenerate =
                f.params.frameGen > 1 && renderer->CanPresentGenerated() && frameGenScreenSafe();
            fgCaptured = canGenerate;
            // Where nonblocking timestamp data is available, account for GPU
            // work as well as CPU submission. Never wait on a new GPU query.
            const double gpuMs = renderer->LastGpuMs();
            const double renderCost = std::isfinite(gpuMs) && gpuMs > 0.0 ? std::max(work, gpuMs) : work;
            fgPacer.ObserveGeneratedGpuMs(renderer->TakeGeneratedGpuMs());
            fgPacer.ObserveGeneratedGpuMs(renderer->TakeGeneratedGpuMs(true), true);
            fgPacer.RealFrame(realEnd, canGenerate ? f.params.frameGen : 1, renderCost);
            if (canGenerate)
                fgPacer.Pump(
                    idleUntil,
                    [&](int i, int n, double phase) {
                        return renderer->PresentGenerated(i, n, phase);
                    },
                    [&] {
                        return renderer->GeneratedFrameSlotReady();
                    });
        }
        if (f.localPaused)
            animationAt = frameStart; // texture animation stands still while paused
        const auto elapsedAnimationTicks = (frameStart - animationAt) / BlockLibrary::kAnimationTick;
        if (elapsedAnimationTicks > 0) {
            animationAt += elapsedAnimationTicks * BlockLibrary::kAnimationTick;
            animationStep += modHost.TextureSteps(static_cast<uint64_t>(elapsedAnimationTicks));
            // Keep time advancing in menus, but upload only the current sample when the world returns.
            if (platform::kOs != platform::Os::Android || f.live || loop->previewLevel) {
                frame::ProfileScope profile(frame::Profiler::TileAnimation);
                levelRenderer->TickAnimation(animationStep);
            }
        }

        auto& profiler = frame::Profiler::Get();
        pluginProfiler = &profiler;
        const double gpuMs = renderer->LastGpuMs();
        profiler.SetLastGpu(std::isfinite(gpuMs) ? gpuMs : -1);
        if (profiler.Enabled() && gpuMs >= 0)
            profiler.Add(frame::Profiler::Gpu, gpuMs);
        if (profiler.FinishFrame(frameStart))
            MeshProfilePrint();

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
            const bool busy =
                !OwnedSession() || (levelRenderer && levelRenderer->AssetsBusy()) || loop->frameStatsAway;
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
#ifdef __APPLE__
            const int displayed = gpu::MetalPresentation::TakeDisplayed();
            debugOverlay.state.displayedFps =
                displayed < 0 ? -1 : static_cast<int>(displayed / seconds + 0.5);
#endif
            int low = debugOverlay.state.fps;
            if (loop->frameMsCount >= 120) {
                static thread_local std::vector<float> recent;
                recent.clear();
                recent.reserve(loop->frameMsCount);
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
                    std::nth_element(recent.begin(), recent.begin() + static_cast<std::ptrdiff_t>(whole),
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
                    effectiveFrameLimit(), fgPacer.BusySkips(), fgPacer.RefusedPresents());
                nextFrameGenLog = now + std::chrono::seconds(5);
            }
            titleAt = now;
            frames = 0;
        }
        return submitted;
    }

    void ClientApplication::paceFrame(FrameContext& f) {
        auto& frameStart = f.frameStart;
        auto& appliedVsync = loop->appliedVsync;
#ifndef __EMSCRIPTEN__
        if (!args.headless) {
            int& appliedFullscreen = frameLocals.appliedFullscreen;
            Clock::time_point& fullscreenSettle = frameLocals.fullscreenSettle;
            if (appliedFullscreen >= 0 && !frameLocals.appliedBorderless && options.borderlessFullscreen) {
                options.fullscreen = true;
                options.Save();
            }
            frameLocals.appliedBorderless = options.borderlessFullscreen;
            if (inputManager.Pressed(Action::Fullscreen)) {
                options.fullscreen = !options.fullscreen;
                options.Save();
            }
            const bool windowFullscreen = platform->IsFullscreen();
            const auto fsNow = Clock::now();
            // An empty SDL display mode keeps the desktop resolution and refresh rate.
            const auto selectedMode = options.borderlessFullscreen
                                          ? display::FullscreenMode{}
                                          : display::Normalize(options.fullscreenMode);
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
        // Android shows few of the frames that reach a monitor faster than it can draw them.
        const bool external = platform && platform->OnExternalScreen();
        const bool wantVsync = !args.headless && (options.vsync || external) && !replayStudio.Exporting();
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
                tasks.Run([] {
                    TrimMemory(true);
                });
            }
            loop->frameStatsAway = background || minimized;
#ifndef __ANDROID__
            const int cap = minimized ? 5 : background ? options.backgroundFps : 0;
            if (cap > 0) {
                const auto target = frameStart + std::chrono::microseconds(1000000 / cap);
                while (Clock::now() < target && away())
                    std::this_thread::sleep_until(
                        std::min(target, Clock::now() + std::chrono::milliseconds(5)));
            }
#endif
        }
        const int fpsCap = effectiveFrameLimit();
#ifdef __ANDROID__
        static thread_local platform::AndroidFramePacer displayPacer;
        // Its pulses are those of the built-in screen.
        if (displayPacer.Wait(wantVsync && !external && !loop->frameStatsAway && f.params.frameGen <= 1,
                              fpsCap)) {
            loop->paceDeadline = {};
            return;
        }
#endif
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
