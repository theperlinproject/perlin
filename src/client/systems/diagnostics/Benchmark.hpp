#pragma once
#include <cstdint>
#include <string>
#include <span>
#include <vector>

namespace perlin::bench {
    struct Settings {
        double seconds = 60.0;
        double warmupSeconds = 10.0;
        uint64_t seed = 8675309;
        bool exitWhenDone = false;
        // false: hold the path's starting pose, so after the warm-up loads everything the recorded frames
        // measure rendering of one fixed scene rather than rendering plus loading
        bool moving = true;
        // chat commands run once, right after the first pose is set (";" between them), e.g. to summon mobs
        // around the camera so entity rendering shows in the numbers
        std::string commands;
        std::string output;
    };

    struct Stats {
        size_t frames = 0;
        double seconds = 0;
        double averageFps = 0;
        double low1Fps = 0;
        double low01Fps = 0;
        double slowest1Fps = 0, slowest01Fps = 0;
        double medianMs = 0, p95Ms = 0, p99Ms = 0, worstMs = 0, bestMs = 0;
        size_t hitches = 0;
        // frames produced by frame generation in the recorded span, and every frame that reached the screen
        size_t generatedFrames = 0;
        double shownFps = 0;
        // time between consecutive frames reaching the screen (real or generated): even pacing keeps these close
        double shownIntervalMedianMs = 0, shownIntervalP95Ms = 0;
    };

    Stats Compute(std::vector<double> frameMs, size_t generatedFrames = 0,
                  std::vector<double> shownIntervals = {});

    struct Pose {
        double x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0;
    };
    Pose PathAt(double t);

    struct Telemetry {
        size_t samples = 0, unfocusedFrames = 0, resolutionChanges = 0, shaderNotReadyFrames = 0;
        int firstWidth = 0, firstHeight = 0, minEffectiveDistance = 0, minGrantedDistance = 0;
        float minScale = 1.0f, maxScale = 1.0f;
        size_t meshedAtStart = 0, meshedAtEnd = 0, peakPending = 0;
        size_t gpuCullFrames = 0, occlusionFrames = 0, reusedCullFrames = 0, asyncCullFrames = 0,
               safeModeFrames = 0;
        size_t localIndexFrames = 0, lateSkyFrames = 0, bloomMaskedFrames = 0, hizDispatches = 0,
               nearFirstFrames = 0;
        uint64_t terrainVertexBytes = 0, terrainIndexBytes = 0, packedVertexBytes = 0;
        void Observe(int width, int height, float scale, int effective, int granted, size_t meshed,
                     size_t pending, bool focused, bool shaderReady);
    };

    struct Report {
        Settings settings;
        Stats stats;
        std::string build, platform, renderer, gpu, shaderPack;
        int width = 0, height = 0, renderDistance = 0;
        float renderScale = 1.0f;
        bool vsync = false;
        int maxFps = 0;
        int frameGen = 1;
        Telemetry telemetry;
        std::vector<double> frameTimesMs;
    };
    std::string ToJson(const Report& report);
    std::string Summary(const Stats& stats);

    enum class Phase { Idle, Joining, Warmup, Recording, Done };

    class Run {
    public:
        explicit Run(Settings s) : settings(std::move(s)) {}
        const Settings& Config() const {
            return settings;
        }
        Phase Current() const {
            return phase;
        }

        void Spawned(double x, double y, double z);
        bool HasSpawn() const {
            return spawned;
        }

        Pose Frame(double frameSeconds, int generated = 0, bool submitted = true);
        size_t GeneratedFrames() const {
            return generated;
        }
        const std::vector<double>& FrameTimes() const {
            return frameMs;
        }
        // intervals between frames shown, kept while recording
        void Shown(std::span<const double> intervalsMs);
        const std::vector<double>& ShownIntervals() const {
            return shownIntervals;
        }
        double Elapsed() const {
            return elapsed;
        }

        float Progress() const;

    private:
        Settings settings;
        Phase phase = Phase::Joining;
        bool spawned = false;
        double sx = 0, sy = 0, sz = 0;
        double elapsed = 0, recorded = 0;
        double pendingFrameMs = 0;
        std::vector<double> frameMs;
        size_t generated = 0;
        std::vector<double> shownIntervals;
    };
}
