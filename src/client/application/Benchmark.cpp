#include "client/application/ClientApplication.hpp"
#include "client/application/SceneActors.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/crash/CrashHandler.hpp"
#include "client/services/update/Updater.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "util/Env.hpp"
#include "util/FileIo.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "util/Paths.hpp"
#include "util/Platform.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>

namespace perlin {
    namespace {
        // Plugins count the numbers of their forms up from the first one.
        constexpr uint32_t kResultsForm = session::ServerUiState::kFirstLocalForm + 0x0FFFFFFFu;

        std::string ResultsForm(const bench::Stats& stats) {
            std::string text;
            const auto line = [&](const std::string& label, double value) {
                text += (text.empty() ? "" : "\n") + label + ": " + std::to_string(std::lround(value));
            };
            line(i18n::TrOr("perlin.benchmark.average", "Average FPS"), stats.averageFps);
            line(i18n::TrOr("perlin.benchmark.low1", "1% Low FPS"), stats.low1Fps);
            line(i18n::TrOr("perlin.benchmark.low01", "0.1% Low FPS"), stats.low01Fps);
            if (stats.generatedFrames > 0)
                line(i18n::TrOr("perlin.benchmark.shown", "FPS with Frame Generation"), stats.shownFps);

            json::Value done = json::Value::MakeObject();
            done.Set("text", json::Value(i18n::TrOr("gui.done", "Done")));
            json::Value buttons = json::Value::MakeArray();
            buttons.Push(std::move(done));
            json::Value form = json::Value::MakeObject();
            form.Set("type", json::Value("form"));
            form.Set("title", json::Value(i18n::TrOr("perlin.benchmark.results", "Benchmark Results")));
            form.Set("content", json::Value(text));
            form.Set("packLayout", json::Value(false));
            form.Set("buttons", std::move(buttons));
            return form.Dump();
        }
    }

    void ClientApplication::startBenchmark(bench::Settings settings) {
#ifdef PERLIN_SINGLEPLAYER
        if (benchmark && benchmark->Active())
            return;
        Log("benchmark", "starting: {} s recorded after {} s of warmup, seed {}", settings.seconds,
            settings.warmupSeconds, settings.seed);
        if constexpr (platform::kDetectsCrashes)
            platform::DisarmCrashMarker();

        if (session && hud)
            leaveToServerList(*hud);
        singleplayerServer.Stop();
        bench::Driver::Environment environment;
        sceneStarted = std::chrono::steady_clock::now();
        if (settings.scene != bench::Scene::None) {
            options.savedSceneDistance = options.renderDistance;
            options.renderDistance = std::min(settings.requestedDistance, platform::RenderDistanceLimit(128));
            sceneActors.clear();
            Log("benchmark", "scene {} requesting {} chunks and {} actors", bench::SceneName(settings.scene),
                options.renderDistance, settings.sceneActors);
        } else {
            std::error_code ec;
            std::filesystem::remove_all(paths::DataDir() + "/benchmark-world", ec);
            if (const char* mode = PERLIN_ENV("PERLIN_BENCHMARK_WORLD"))
                environment.worldOnlyMode = std::atoi(mode);
            if (const char* cmds = PERLIN_ENV("PERLIN_BENCHMARK_CMDS"))
                environment.commands = cmds;
        }
        benchmark = std::make_unique<bench::Driver>(std::move(settings), std::move(environment));
        pluginBenchmark = {};
        benchmarkTelemetry = {};
        benchmarkGeneratedSeen = fgPacer.GeneratedShown();
        fgPacer.TrackPacing(true);
#else
        if (settings.scene != bench::Scene::None) {
            Log("benchmark", "Scene tests require a singleplayer build");
            platform->isRunning = false;
        }
        setStatusHint("This build has no singleplayer, which the benchmark needs.");
#endif
    }

    void ClientApplication::updateBenchmark(FrameContext& f) {
        if (!benchmark)
            return;
        bench::Driver::Observation seen;
        seen.frameStart = f.frameStart;
        seen.liveExists = f.live != nullptr;
        seen.worldLive = f.live && f.live->Loading().Initialized();
        seen.worldReady = sessionReady;
        seen.hasSession = session != nullptr;
        seen.previousFrameSubmitted = loop->previousFrameSubmitted;
        const physics::State& s = player.State();
        seen.x = s.x;
        seen.y = s.y;
        seen.z = s.z;
        {
            const uint64_t shownNow = fgPacer.GeneratedShown();
            seen.generatedFrames = static_cast<int>(shownNow - benchmarkGeneratedSeen);
            benchmarkGeneratedSeen = shownNow;
        }
        // These presentation intervals belong to the preceding frame. Drain before
        // Step changes the phase, including the last recorded frame, and retain capacity.
        benchmark->Shown(fgPacer.ShownIntervals());
        fgPacer.ClearShownIntervals();
        const auto& config = benchmark->Current().Config();
        const bool scene = config.scene != bench::Scene::None;
        bench::Driver::Action action;
        // An initialized session can still be drawing only the loading screen.
        // Keep the camera at spawn until terrain and the gameplay HUD can draw.
        const bool gameplayRun = !scene && !benchmark->WorldOnlyRequested();
        if (gameplayRun && !benchmark->Current().HasSpawn()) {
            seen.worldReady = seen.worldReady && !worldCovered() && levelRenderer &&
                              levelRenderer->UploadedChunks() > 0 && (!options.showHud || hudState.visible);
        }
        if ((scene || gameplayRun) && !benchmark->Current().HasSpawn() &&
            f.frameStart - sceneStarted > std::chrono::seconds(180)) {
            action.ended = true;
            action.log = "Benchmark timed out waiting for the generated world";
        } else
            action = benchmark->Step(seen);
        // Far views take minutes to generate. A kept world lets the next test start from the saved one.
        const bool keepWorld = scene && PERLIN_ENV("PERLIN_SCENE_TEST_KEEP_WORLD");
        if (action.join)
            joinSingleplayer(paths::DataDir() + (scene ? "/benchmarks/scene-world" : "/benchmark-world"),
                             action.join->seed, action.join->mode, keepWorld);
        for (const std::string& command : action.commands)
            session->SendCommand(command);
        if (action.log)
            Log("benchmark", "{}", *action.log);
        if (action.pose) {
            if (scene && !action.finished) {
                // ModTeleport is consumed by the next player update. Move
                // this frame's camera and actor stage together, even on warps.
                camera.x = static_cast<float>(action.pose->x);
                camera.y = static_cast<float>(action.pose->y) + player.EyeOffset();
                camera.z = static_cast<float>(action.pose->z);
                f.sceneStorm = config.scene == bench::Scene::Storm || config.scene == bench::Scene::Combined;
                if (config.sceneActors) {
                    bench::UpdateSceneActors(sceneActors, config, *action.pose,
                                             benchmark->Current().Elapsed());
                    f.sceneActors = sceneActors;
                }
                // Diagnostics: PERLIN_SCENE_TEST_SCREENSHOT=<path> saves one frame once
                // the scene has run for PERLIN_SCENE_TEST_SCREENSHOT_AT seconds (default 10).
                static const char* shotPath = std::getenv("PERLIN_SCENE_TEST_SCREENSHOT");
                static const double shotAt = std::getenv("PERLIN_SCENE_TEST_SCREENSHOT_AT")
                                                 ? std::atof(std::getenv("PERLIN_SCENE_TEST_SCREENSHOT_AT"))
                                                 : 10.0;
                static bool shotTaken = false;
                if (shotPath && !shotTaken && benchmark->Current().Elapsed() >= shotAt) {
                    shotTaken = true;
                    renderer->RequestScreenshot(shotPath);
                }
            }
            player.ModTeleport(action.pose->x, action.pose->y, action.pose->z, false);
            camera.yaw = action.pose->yaw;
            camera.pitch = std::clamp(action.pose->pitch, -89.0f, 89.0f);
            camera.mode = PerspectiveMode::FirstPerson;
        }
        if (action.status)
            setStatusHint(*action.status);
        if (action.ended) {
            if (scene) {
                options.renderDistance = std::exchange(options.savedSceneDistance, 0);
                platform->isRunning = false;
            }
            benchmark.reset();
            fgPacer.TrackPacing(false);
        } else if (action.finished)
            finishBenchmark();
    }

    void ClientApplication::finishBenchmark() {
        if (!benchmark)
            return;
        bench::Report report;
        report.settings = benchmark->Current().Config();
        report.stats =
            bench::Compute(benchmark->Current().FrameTimes(), benchmark->Current().GeneratedFrames(),
                           benchmark->Current().ShownIntervals());
        const auto& stats = report.stats;
        pluginBenchmark = {static_cast<uint32_t>(bench::Phase::Done),
                           stats.seconds,
                           stats.frames,
                           stats.averageFps,
                           stats.low1Fps,
                           stats.low01Fps,
                           stats.p95Ms,
                           stats.p99Ms,
                           stats.worstMs};
        report.telemetry = benchmarkTelemetry;
        report.frameTimesMs = benchmark->Current().FrameTimes();
        report.renderScale = benchmarkTelemetry.samples ? benchmarkTelemetry.minScale : 1.0f;
        report.build = update::BuildLabel();
        report.platform = platform::kName;
        if (renderer) {
            report.renderer = renderer->RendererName();
            report.gpu = renderer->GpuDescription();
            report.shaderPack = renderer->JavaShaderPackActive() ? options.shaderPack : std::string();
        }
        int w = 0, h = 0;
        replayStudio.FramebufferSizeEffective(w, h);
        report.width = w;
        report.height = h;
        report.renderDistance = options.renderDistance;
        report.vsync = options.vsync;
        report.maxFps = effectiveFrameLimit();
        report.telemetry.frameWorkers = workers ? workers->Size() : 0;
        report.frameGen = std::max(1, fgActive);
        const std::string json = bench::ToJson(report);
        std::string file = report.settings.output;
        if (file.empty()) {
            const std::string dir = paths::DataDir() + "/benchmarks";
            paths::EnsureDir(dir);
            const std::time_t t = std::time(nullptr);
            char stamp[32];
            std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H.%M.%S", std::localtime(&t));
            const auto name = bench::SceneName(report.settings.scene);
            file = dir + "/" + stamp + (name.empty() ? std::string{} : "-" + std::string(name)) + ".json";
        }
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        output << json;
        output.close();
        if (!output)
            Log("benchmark", "Could not write report to {}", file);
        if (report.settings.scene != bench::Scene::None) {
            options.renderDistance = std::exchange(options.savedSceneDistance, 0);
            if (report.settings.sceneActors && report.telemetry.scenePeakDrawn == 0)
                Log("benchmark", "No scene actors were drawn. Check the resource pack and renderer.");
        }
        const std::string summary = bench::Summary(report.stats);
        Log("benchmark", "{} -> {}", summary, file);
        std::printf("%s", json.c_str());
        std::fflush(stdout);
        setStatusHint("Benchmark: " + summary);
        const bool exit = report.settings.exitWhenDone;
        if (!exit && session)
            session->ServerUi().OpenLocalForm(kResultsForm, ResultsForm(report.stats));
        benchmark.reset();
        fgPacer.TrackPacing(false);
        if (exit && platform)
            platform->isRunning = false;
    }
}
