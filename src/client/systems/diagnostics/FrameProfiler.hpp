#pragma once
#include "client/systems/diagnostics/FrameSummary.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perlin::frame {
    class ProfileScope;

    class Profiler {
    public:
        enum Stage {
            Logic,
            LevelUpdate,
            LevelRender,
            Entities,
            Hand,
            Hud,
            EndFrame,
            Frame,
            Particles,
            Weather,
            Input,
            Session,
            Prep,
            Tick,
            Gpu,
            FormLayout,
            FormScene,
            HudLayout,
            HudScene,
            UiGeometry,
            UiUpload,
            HudState,
            RayVolume,
            FormScroll,
            MeshDemand,
            MeshSchedule,
            MeshUpload,
            Audio,
            TileAnimation,
            FrameAcquire,
            Present,
            JavaPackRecord,
            TranslucentSort,
            UiTextureLoad,
            TerrainPage,
            TerrainIndices,
            EntityActors,
            EntityPoses,
            EntityParticles,
            EntityLabels,
            FrameUploads,
            SkinDispatch,
            CommandRecording,
            FrameSubmit,
            FrameCleanup,
            PostSetup,
            DeviceBegin,
            SurfaceAcquire,
            BlockEntities,
            Packets,
            PlayerMovement,
            ActorSnapshot,
            kStages
        };

        static Profiler& Get() {
            static Profiler profiler;
            return profiler;
        }
        void RefreshSettings() {
            const bool next = diagnostics::Profile().enabled;
            if (enabled == next)
                return;
            enabled = next;
            std::ranges::fill(total, 0.0);
            std::ranges::fill(worst, 0.0);
            std::ranges::fill(last, 0.0);
            frameTimes.clear();
            frames = 0;
            typicalMs = 0;
        }

        bool Enabled() const {
            return enabled;
        }
        // The stages are always timed on the thread that draws, for the summary in the log.
        static bool Recording() {
            return recording;
        }
        void Add(Stage stage, double ms) {
            total[stage] += ms;
            last[stage] += ms;
        }

        void AddToAverage(Stage stage, double ms) {
            total[stage] += ms;
        }

        // Work inside a stage that may explain a slow frame. The name lives as long as the program.
        void Note(std::string_view name, double ms) {
            if (ms > longest.ms)
                longest = {name, ms};
        }

        // What a slow frame waited for.
        void Explain(std::string text) {
            detail = std::move(text);
        }

        FrameSummary& Summary() {
            return summary;
        }

        void SetLastGpu(double ms) {
            lastGpu = ms >= 0 ? ms : -1;
        }
        struct Sample {
            uint64_t sequence = 0;
            double ms = 0, gpuMs = -1;
            bool measured = false;
            std::array<double, kStages> stages{};
        };
        // The plugin pump and FinishFrame both run on the client thread.
        template <class Name, class Visit>
        void Trace(uint64_t after, uint32_t limit, Name name, Visit visit) {
            traceRemaining = history.size();
            for (auto stage : kNames)
                name(stage);
            auto next = completed > stored ? completed - stored : 0;
            next = std::max(after, next);
            while (next < completed && limit--) {
                visit(history[next % history.size()]);
                ++next;
            }
        }

        bool FinishFrame(std::chrono::steady_clock::time_point frameStart) {
            const double frameMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frameStart)
                    .count();
            ++completed;
            if (traceRemaining) {
                auto& sample = history[(completed - 1) % history.size()];
                sample.sequence = completed;
                sample.ms = frameMs;
                sample.gpuMs = lastGpu;
                sample.measured = recording;
                std::ranges::copy(own, sample.stages.begin());
                stored = std::min(stored + 1, history.size());
                --traceRemaining;
            } else
                stored = 0;
            if (recording)
                slowFrame = summary.Add(frameMs, own, longest, detail);
            std::ranges::fill(own, 0.0);
            longest = {};
            detail.clear();
#ifndef __EMSCRIPTEN__
            recording = true;
#else
            recording = enabled; // the clock of the browser is slow
#endif
            if (!enabled)
                return false;
            total[Frame] += frameMs;
            last[Frame] = frameMs;
            if (typicalMs > 0.0 && frameMs > typicalMs * 2.0 && frameMs > typicalMs + kHitchMarginMs)
                LogHitch(frameMs);
            typicalMs =
                typicalMs <= 0.0 ? frameMs : typicalMs * 0.95 + std::min(frameMs, typicalMs * 3.0) * 0.05;
            for (int i = 0; i < kStages; i++) {
                worst[i] = std::max(worst[i], last[i]);
                last[i] = 0;
            }
            frameTimes.push_back(frameMs);
            ++frames;
            // The report window includes time spent logging hitches, unlike the frame sample.
            const auto now = std::chrono::steady_clock::now();
            if (frames == 1)
                reportStart = frameStart;
            if (frames < kReportFrameCount && now - reportStart < kReportInterval)
                return false;
            Report();
            return true;
        }

        // The line about the frame that just ended, when it was a slow one.
        std::optional<std::string> TakeSlowFrame() {
            return std::exchange(slowFrame, std::nullopt);
        }

    private:
        friend class ProfileScope;
        static inline thread_local bool recording = false;
        static inline thread_local ProfileScope* open = nullptr;
        static constexpr double kHitchMarginMs = 6.0;
        static constexpr int kReportFrameCount = 240;
        static constexpr auto kReportInterval = std::chrono::seconds(5);

        void LogHitch(double frameMs) const {
            std::string line = "hitch " + std::to_string(static_cast<int>(frameMs)) + " ms (typical " +
                               std::to_string(static_cast<int>(typicalMs)) + "):";
            char buf[64];
            for (int i = 0; i < kStages; i++)
                if (i != Frame && last[i] >= 1.0) {
                    std::snprintf(buf, sizeof(buf), " %s=%.1f", kNames[i], last[i]);
                    line += buf;
                }
            Log("profile", "{}", line);
        }

        void Report() {
            std::ranges::sort(frameTimes);
            const size_t sampleCount = frameTimes.size();
            const auto percentile = [&](size_t percent) {
                return frameTimes[(sampleCount * percent - 1) / 100];
            };
            const double p99 = percentile(99);
            char buf[96];
            std::string line = "avg ms:";
            for (int i = 0; i < kStages; i++) {
                std::snprintf(buf, sizeof(buf), " %s=%.2f", kNames[i], total[i] / frames);
                line += buf;
            }
            line += " | worst ms:";
            for (int i = 0; i < kStages; i++) {
                std::snprintf(buf, sizeof(buf), " %s=%.2f", kNames[i], worst[i]);
                line += buf;
            }
            std::snprintf(buf, sizeof(buf), " | avg %.1f fps, 1%% low %.1f fps",
                          total[Frame] > 0 ? 1000.0 * frames / total[Frame] : 0.0,
                          p99 > 0 ? 1000.0 / p99 : 0.0);
            line += buf;
            std::snprintf(buf, sizeof(buf), " | frame ms p50=%.2f p95=%.2f p99=%.2f", percentile(50),
                          percentile(95), p99);
            line += buf;
            Log("profile", "{}", line);
            std::ranges::fill(total, 0.0);
            std::ranges::fill(worst, 0.0);
            frameTimes.clear();
            frames = 0;
        }

        static constexpr const char* kNames[kStages] = {"logic",
                                                        "level update",
                                                        "level render",
                                                        "entities",
                                                        "hand",
                                                        "hud",
                                                        "end frame",
                                                        "frame",
                                                        "particles",
                                                        "weather",
                                                        "input",
                                                        "session",
                                                        "prep",
                                                        "tick",
                                                        "gpu",
                                                        "form layout",
                                                        "form scene",
                                                        "hud layout",
                                                        "hud scene",
                                                        "ui geometry",
                                                        "ui upload",
                                                        "hud state",
                                                        "ray volume",
                                                        "form scroll",
                                                        "mesh demand",
                                                        "mesh schedule",
                                                        "mesh upload",
                                                        "audio",
                                                        "tile animation",
                                                        "frame acquire",
                                                        "present",
                                                        "java pack record",
                                                        "translucent sort",
                                                        "ui texture load",
                                                        "terrain page",
                                                        "terrain indices",
                                                        "entity actors",
                                                        "entity poses",
                                                        "entity particles",
                                                        "entity labels",
                                                        "frame uploads",
                                                        "skin dispatch",
                                                        "command recording",
                                                        "frame submit",
                                                        "frame cleanup",
                                                        "post setup",
                                                        "device begin",
                                                        "surface acquire",
                                                        "block entities",
                                                        "packets",
                                                        "player movement",
                                                        "actor snapshot"};
        bool enabled = diagnostics::Profile().enabled;
        double total[kStages] = {};
        double worst[kStages] = {};
        double last[kStages] = {};
        double own[kStages] = {};
        double lastGpu = -1;
        std::array<Sample, 256> history{};
        size_t stored = 0, traceRemaining = 0;
        uint64_t completed = 0;
        FrameSummary summary{kNames};
        NamedWork longest;
        std::string detail;
        std::optional<std::string> slowFrame;
        double typicalMs = 0.0; // Smoothed frame time in ms, carried across report windows.
        std::vector<double> frameTimes;
        int frames = 0;
        std::chrono::steady_clock::time_point reportStart{};
    };

    // Scopes may lie inside each other. Each stage also gets its time without the scopes inside it.
    class ProfileScope {
    public:
        explicit ProfileScope(Profiler::Stage stage) : stage(stage), timed(Profiler::Recording()) {
            if (!timed)
                return;
            outer = std::exchange(Profiler::open, this);
            start = std::chrono::steady_clock::now();
        }
        ~ProfileScope() {
            if (!timed)
                return;
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            Profiler::open = outer;
            if (outer)
                outer->insideMs += ms;
            auto& profiler = Profiler::Get();
            profiler.own[stage] += ms - insideMs;
            if (profiler.Enabled())
                profiler.Add(stage, ms);
        }
        ProfileScope(const ProfileScope&) = delete;
        ProfileScope& operator=(const ProfileScope&) = delete;

    private:
        Profiler::Stage stage;
        bool timed;
        ProfileScope* outer = nullptr;
        double insideMs = 0;
        std::chrono::steady_clock::time_point start;
    };

    // Names a piece of work whose time the summary tells when a slow frame is due to it.
    class NoteScope {
    public:
        explicit NoteScope(std::string_view name) : name(name), timed(Profiler::Recording()) {
            if (timed)
                start = std::chrono::steady_clock::now();
        }
        ~NoteScope() {
            if (timed)
                Profiler::Get().Note(
                    name, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                              .count());
        }
        // For work whose name is known only after it ran.
        void Rename(std::string_view now) {
            name = now;
        }
        NoteScope(const NoteScope&) = delete;
        NoteScope& operator=(const NoteScope&) = delete;

    private:
        std::string_view name;
        bool timed;
        std::chrono::steady_clock::time_point start;
    };
}
