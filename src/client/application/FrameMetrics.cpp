#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/crash/CrashHandler.hpp"
#include "client/systems/diagnostics/FrameBound.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/ui/Hud.hpp"
#include "util/GamePerformance.hpp"
#include "util/Log.hpp"
#include "util/PerformancePolicy.hpp"
#include "util/SystemInfo.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace perlin {
    namespace {
        // What decides how much the graphics card has to draw.
        std::string DescribeGraphics(const Options& o) {
            char text[320];
            std::snprintf(
                text, sizeof text,
                "distance %d, resolution %d%%, upscaler %s, antialiasing %d, shadows %d (distance %d "
                "quality %d), fancy %d, clouds %d, dynamic lights %s, bloom %.2f, motion blur %.2f, "
                "shader pack %d, custom sky %d",
                o.renderDistance, o.renderResolution, o.upscaler.c_str(), o.antiAliasing, o.shadows,
                o.shadowDistance, o.shadowQuality, o.fancyGraphics, o.clouds ? o.cloudRange : 0,
                o.dynamicLights.c_str(), static_cast<double>(o.bloom), static_cast<double>(o.motionBlur),
                !o.shaderPack.empty(), o.customSkies);
            return text;
        }
    }

    void ClientApplication::recordPerfLine(const FrameContext& f, bool submitted) {
        struct Window {
            std::vector<float> frameMs; // reused: no allocation once warm
            std::chrono::steady_clock::time_point start{}, last{};
            double cpuStart = 0, gpuSum = 0;
            uint32_t gpuFrames = 0;
            RenderContext::DriverWork driver;
            std::string settings;
        };
        static Window w;
        const auto now = std::chrono::steady_clock::now();
        const int uptime = static_cast<int>(std::chrono::duration<double>(now - loop->startedAt).count());
        auto& profiler = frame::Profiler::Get();
        if (const auto slow = profiler.TakeSlowFrame())
            Log("perf", "slow frame at {} s: {}", uptime, *slow);
        // A failed acquire is part of the gap between frames, not a new frame.
        if (!submitted)
            return;
        if (w.last.time_since_epoch().count() == 0) {
            w.start = w.last = now;
            w.cpuStart = performance::CurrentThreadCpuMilliseconds();
            w.driver = renderer->TotalDriverWork();
            w.frameMs.reserve(4096);
            return;
        }
        w.frameMs.push_back(
            static_cast<float>(std::chrono::duration<double, std::milli>(now - w.last).count()));
        w.last = now;
        if (const double gpu = renderer->LastGpuMs(); gpu >= 0.0) {
            w.gpuSum += gpu;
            ++w.gpuFrames;
        }
        const double seconds = std::chrono::duration<double>(now - w.start).count();
        // Often while the game starts and joins, then rarely enough for a session of many hours.
        const double window = uptime < 300 ? 10.0 : 30.0;
        if (seconds < window || w.frameMs.size() < 2)
            return;
        const double cpuNow = performance::CurrentThreadCpuMilliseconds();
        const auto frames = static_cast<double>(w.frameMs.size());
        double total = 0;
        for (float v : w.frameMs)
            total += v;
        // 1% low: the frame rate of the slowest 1% of frames.
        const size_t worst = std::max<size_t>(1, w.frameMs.size() / 100);
        std::nth_element(w.frameMs.begin(), w.frameMs.end() - static_cast<std::ptrdiff_t>(worst),
                         w.frameMs.end());
        double slowest = 0;
        for (auto it = w.frameMs.end() - static_cast<std::ptrdiff_t>(worst); it != w.frameMs.end(); ++it)
            slowest += *it;
        slowest /= static_cast<double>(worst);
        const auto percentile = [&](size_t percent) {
            const auto at = w.frameMs.begin() + static_cast<std::ptrdiff_t>(w.frameMs.size() * percent / 100);
            std::nth_element(w.frameMs.begin(), at, w.frameMs.end());
            return static_cast<double>(*at);
        };
        const double p50 = percentile(50), p95 = percentile(95);
        const double frameMs = total / frames;
        const double cpuMs = (cpuNow - w.cpuStart) / frames;
        const double sampledGpuMs = renderer->TakeLogGpuMs();
        const auto driver = renderer->TotalDriverWork();
        if (driver.draws < w.driver.draws) // another graphics device started again at 0
            w.driver = {};
        const auto spent = [](uint64_t now, uint64_t before, double count) {
            return count > 0 ? static_cast<double>(now - before) * 1e-6 / count : -1.0;
        };
        const double timedGpuMs =
            spent(driver.gpuNs, w.driver.gpuNs, static_cast<double>(driver.gpuFrames - w.driver.gpuFrames));
        // The other times may be left over from a measurement that ended long ago.
        const double gpuMs = sampledGpuMs >= 0 ? sampledGpuMs
                             : timedGpuMs >= 0 ? timedGpuMs
                             : w.gpuFrames     ? w.gpuSum / w.gpuFrames
                                               : -1.0;
        const double driverMs = driver.threadNs ? spent(driver.threadNs, w.driver.threadNs, frames) : -1.0;
        const double swapMs = driver.presentNs ? spent(driver.presentNs, w.driver.presentNs, frames) : -1.0;
        const int cap = effectiveFrameLimit();
        const double refreshHz = platform ? platform->DisplayRefreshHz() : 0.0;
        const auto period = [](double perSecond) {
            return perSecond > 0 ? 1000.0 / perSecond : 0.0;
        };
        const char* bound = diagnostics::FrameBound(
            {.frame = frameMs,
             .cpu = cpuMs,
             .gpu = gpuMs,
             .driver = driverMs,
             .shortest = std::max({period(cap), options.vsync ? period(refreshHz) : 0.0,
                                   loop->frameStatsAway ? period(options.backgroundFps) : 0.0})});
        // Log checks its format string at compile time: numbers are rounded here, not with {:.1f}.
        char line[256];
        std::snprintf(
            line, sizeof line,
            "fps %.1f frame %.2f ms p50 %.2f p95 %.2f cpu %.2f ms gpu %.2f ms bound %s low1%% %.1f res %dx%d "
            "scale %.0f%%",
            frames / seconds, frameMs, p50, p95, cpuMs, gpuMs, bound, slowest > 0 ? 1000.0 / slowest : 0.0,
            f.width, f.height, static_cast<double>(f.params.renderScale) * 100.0);
        const auto layout = hud ? hud->TakeLayoutWork() : ui::Hud::LayoutWork{};
        const size_t passes = std::max<size_t>(layout.passes, 1);
        Log("perf",
            "{} renderer {}; at {} s; {}; hud layouts {} with {} controls, {} rebuilt, mostly for {}; "
            "chunks {}, entities {}, memory {} MB; "
            "vsync={} refresh_hz={} max_fps={} effective_cap={} away={} background_fps={}",
            line, renderer->RendererName(), uptime, profiler.Summary().Take(), layout.passes,
            layout.controls / passes, layout.rebuilt / passes, layout.passes ? layout.MainCause() : "nothing",
            levelRenderer->MeshedChunks(), loop->frameEntities.size(), sysinfo::ProcessMemory() >> 20,
            options.vsync, refreshHz, options.maxFps, cap, loop->frameStatsAway, options.backgroundFps);
        const auto each = [&](uint64_t now, uint64_t before) {
            return static_cast<uint64_t>(std::llround(static_cast<double>(now - before) / frames));
        };
        std::snprintf(line, sizeof line, "driver thread %.2f ms, swap %.2f ms, gpu %.2f ms", driverMs, swapMs,
                      gpuMs);
        Log("perf",
            "graphics per frame: {}; {} draws, {} pipelines, {} bind groups, {} submits; "
            "buffers {} MB, textures {} MB; thermal {}, power saver {}, game mode {}",
            line, each(driver.draws, w.driver.draws), each(driver.pipelineBinds, w.driver.pipelineBinds),
            each(driver.groupBinds, w.driver.groupBinds), each(driver.submits, w.driver.submits),
            driver.bufferBytes >> 20, driver.textureBytes >> 20, gameSignals.thermal, gameSignals.saver,
            gameSignals.mode);
        if (auto settings = DescribeGraphics(options); settings != w.settings) {
            Log("perf", "settings: {}", settings);
            w.settings = std::move(settings);
        }
#if defined(__ANDROID__)
        platform::ForgetSurvivedCrash();
#endif
        w.frameMs.clear();
        w.gpuSum = 0;
        w.gpuFrames = 0;
        w.start = now;
        w.cpuStart = cpuNow;
        w.driver = driver;
    }

    void ClientApplication::recordFrameStats(bool submitted) {
        const double every = diagnostics::Profile().statsSeconds;
        struct Stats {
            std::vector<double> frameMs;
            std::chrono::steady_clock::time_point last{}, windowStart{};
            double cpuStart = 0;
            uint64_t rendered = 0, parallelPasses = 0, parallelCommands = 0;
            uint64_t hudFrames = 0, chatFrames = 0, queuedNotices = 0;
        };
        static Stats st;
        if (every <= 0.0) {
            if (st.last.time_since_epoch().count())
                st = {};
            return;
        }
        if (submitted && st.last.time_since_epoch().count() != 0) {
            ++st.rendered;
            st.hudFrames += hudState.visible;
            st.chatFrames += hudState.visible && !hudState.chatLines.empty();
            st.queuedNotices += !notifications.Empty();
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
        auto& sorted = st.frameMs;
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
        Log("framestats",
            "api={} frames={} hud_visible={} chat_visible={} notices_queued={} parallel_passes={} recorded_commands={}",
            renderer->ActiveRendererId(), st.rendered, st.hudFrames, st.chatFrames, st.queuedNotices,
            st.parallelPasses, st.parallelCommands);
        st.hudFrames = st.chatFrames = st.queuedNotices = 0;
        st.rendered = st.parallelPasses = st.parallelCommands = 0;
        st.frameMs.clear();
        st.windowStart = now;
        st.cpuStart = cpuNow;
    }
}
