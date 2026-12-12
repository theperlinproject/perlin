// DeviceTuner: per-device selection between equivalent render paths.
#include "client/systems/renderer/gpu/DeviceTuner.hpp"
#include "client/systems/renderer/gpu/DepthPyramidPlan.hpp"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>

using perlin::gpu::DeviceTuner;
using perlin::gpu::Tunable;
using perlin::gpu::TunerSample;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    }

    // Runs frames with a 3-frame readback latency. `costOn/costOff` are the
    // GPU times of the two paths; `noise` adds uniform jitter.
    struct Sim {
        DeviceTuner tuner;
        std::deque<std::pair<TunerSample, double>> inflight;
        std::mt19937 rng{7};
        int decisions = 0;
        bool Frame(uint64_t scene, bool fallback, double costOn, double costOff, double noise,
                   bool canMeasure = true) {
            tuner.BeginFrame(scene, canMeasure);
            const bool on = tuner.Choose(Tunable::TerrainPrepass, true, fallback);
            std::uniform_real_distribution<double> j(-noise, noise);
            inflight.emplace_back(tuner.Sample(), (on ? costOn : costOff) + j(rng));
            if (inflight.size() > 3) {
                auto [s, ms] = inflight.front();
                inflight.pop_front();
                if (s && tuner.Observe(s, ms))
                    ++decisions;
            }
            return on;
        }
    };
}

int main() {
    {
        // The alternative is clearly faster: two agreeing trials switch to it.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 3000; i++)
            s.Frame(1, false, 5.0, 7.0, 0.2);
        Check(s.tuner.Decided(Tunable::TerrainPrepass), "decides when one path is faster");
        Check(s.tuner.Value(Tunable::TerrainPrepass), "picks the faster (on) path");
    }
    {
        // The default is faster: it is confirmed, never switched.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 3000; i++)
            s.Frame(1, true, 7.0, 5.0, 0.2);
        Check(s.tuner.Decided(Tunable::TerrainPrepass), "confirms a faster default");
        Check(!s.tuner.Value(Tunable::TerrainPrepass), "switches off when off is faster");
    }
    {
        // Equal cost with noise: never leaves the default.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 6000; i++)
            s.Frame(1, true, 6.0, 6.0, 0.5);
        Check(s.tuner.Value(Tunable::TerrainPrepass), "noise does not switch away from the default");
    }
    {
        // A camera that never holds still: no trial completes, default kept,
        // and during trials the path alternates only while stable.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 3000; i++)
            s.Frame(static_cast<uint64_t>(i / 10), false, 5.0, 7.0, 0.1);
        Check(!s.tuner.Decided(Tunable::TerrainPrepass), "unstable view does not decide");
        Check(!s.tuner.Value(Tunable::TerrainPrepass), "unstable view keeps the default");
    }
    {
        // Unmeasurable frames (no timestamps / another trial) never test.
        Sim s;
        s.tuner.SetDevice("dev");
        bool flipped = false;
        for (int i = 0; i < 2000; i++)
            flipped |= s.Frame(1, false, 5.0, 7.0, 0.1, false);
        Check(!flipped, "no alternate path on unmeasurable frames");
    }
    {
        // Unsupported alternative: always the fallback.
        DeviceTuner t;
        t.SetDevice("dev");
        bool any = false;
        for (int i = 0; i < 500; i++) {
            t.BeginFrame(1, true);
            any |= t.Choose(Tunable::TerrainPrepass, false, false);
        }
        Check(!any, "unsupported path is never selected");
    }
    {
        // Unsupported paths must remain off even with an on-by-default policy
        // or a cached positive decision from a previous driver/renderer path.
        DeviceTuner t;
        t.SetDevice("dev");
        t.SetBucket(3);
        t.Load("dev|3|terrain-prepass=1\ndev|3|world-fill=1\n");
        t.BeginFrame(1, true);
        Check(!t.Choose(Tunable::TerrainPrepass, false, true), "unsupported path ignores stored on decision");
        Check(!t.Value(Tunable::TerrainPrepass), "unsupported path reports off");
        Check(!t.TrialActive() && !t.Sample(), "unsupported path is not measured");
        t.BeginFrame(1, true);
        Check(t.Choose(Tunable::TerrainPrepass, true, false), "stored decision retained for supported path");
        Check(t.Save().find("world-fill") == std::string::npos, "obsolete fill decision discarded");
    }
    {
        DeviceTuner t;
        t.SetDevice("dev");
        t.BeginFrame(1, true);
        Check(!t.Choose(Tunable::TerrainPrepass, false, true), "unsupported path ignores on default");
        TunerSample pending;
        for (int i = 0; i < 100 && !pending; ++i) {
            t.BeginFrame(1, true);
            t.Choose(Tunable::TerrainPrepass, true, true);
            pending = t.Sample();
        }
        Check(t.TrialActive() && bool(pending), "trial has a pending sample");
        t.BeginFrame(1, true);
        Check(!t.Choose(Tunable::TerrainPrepass, false, true), "becoming unsupported turns path off");
        Check(!t.TrialActive() && !t.Sample(), "unsupported frame aborts active trial");
        Check(!t.Observe(pending, 1.0), "late result from aborted trial is ignored");
    }
    {
        // Persistence: decision is stored per device and resolution bucket and
        // other devices' lines survive a save.
        Sim s;
        s.tuner.SetDevice("devA");
        s.tuner.SetBucket(3);
        s.tuner.Load("devB|3|terrain-prepass=1\n");
        for (int i = 0; i < 3000; i++)
            s.Frame(1, true, 7.0, 5.0, 0.1);
        const std::string saved = s.tuner.Save();
        Check(saved.find("devB|3|terrain-prepass=1") != std::string::npos, "other devices preserved");
        Check(saved.find("devA|3|terrain-prepass=0") != std::string::npos, "own decision stored");
        DeviceTuner fresh;
        fresh.SetDevice("devA");
        fresh.SetBucket(3);
        fresh.Load(saved);
        fresh.BeginFrame(9, true);
        Check(!fresh.Choose(Tunable::TerrainPrepass, true, true), "stored decision applied on next launch");
        DeviceTuner other;
        other.SetDevice("devA");
        other.SetBucket(5);
        other.Load(saved);
        other.BeginFrame(9, true);
        Check(other.Choose(Tunable::TerrainPrepass, true, true),
              "other resolution bucket uses its own default");
    }
    {
        // Late or missing readbacks abandon the trial without deciding.
        DeviceTuner t;
        t.SetDevice("dev");
        for (int i = 0; i < 1000; i++) {
            t.BeginFrame(1, true);
            t.Choose(Tunable::TerrainPrepass, true, false);
        }
        Check(!t.Decided(Tunable::TerrainPrepass), "no decision without timings");
        Check(!t.Observe(TunerSample{12345, 0}, 1.0), "stale sample rejected");
    }
    using perlin::gpu::DepthPyramidPlan;
    Check(DeviceTuner::BucketFor(3440, 1440) != DeviceTuner::BucketFor(2560, 1920),
          "equal area different aspect ratio");
    Check(DeviceTuner::BucketFor(5120, 1440) != DeviceTuner::BucketFor(3440, 1440), "32:9 and 21:9 distinct");
    for (const auto& size : {std::pair{3440u, 1440u}, std::pair{5120u, 1440u}, std::pair{7680u, 2160u},
                             std::pair{3441u, 1441u}}) {
        DepthPyramidPlan plan;
        Check(DepthPyramidPlan::Build(size.first, size.second, 128ull * 1024 * 1024, plan),
              "wide depth pyramid fits");
        uint64_t w = size.first, h = size.second, total = 0;
        for (uint32_t i = 0; i < plan.levels; ++i) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            Check(plan.offsets[i] == total, "wide mip offset exact");
            total += w * h;
        }
        Check(w == 1 && h == 1 && total == plan.floats, "wide mip chain complete");
        Check(!DepthPyramidPlan::Build(size.first, size.second, total * sizeof(float) - 1, plan),
              "respect device buffer limit");
    }
    DepthPyramidPlan rejected;
    Check(!DepthPyramidPlan::Build(0, 1440, 1ull << 40, rejected), "zero-size surface rejected");
    Check(!DepthPyramidPlan::Build(0xffffffffu, 0xffffffffu, 1ull << 40, rejected), "overflow rejected");
    Check(DeviceTuner::BucketFor(1920, 1080) != DeviceTuner::BucketFor(3840, 2160), "1080p and 4K differ");
    Check(DeviceTuner::BucketFor(1920, 1080) == DeviceTuner::BucketFor(1920, 1200),
          "similar sizes share a bucket");
    if (failures)
        return EXIT_FAILURE;
    std::puts("device_tuner_selftest: ok");
    return 0;
}
