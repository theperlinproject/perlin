// DeviceTuner: per-device selection between equivalent render paths.
#include "client/systems/renderer/gpu/device/DeviceTuner.hpp"
#include "client/systems/renderer/gpu/terrain/DepthPyramidPlan.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <deque>
#include <random>

using perlin::gpu::DeviceTuner;
using perlin::gpu::Tunable;
using perlin::gpu::TunerSample;

namespace {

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

TEST(DeviceTuner, MetalReplayNeedsTwoMatchingGpuTrials) {
    DeviceTuner t;
    t.SetDevice("metal");
    for (int trial = 0; trial < 2; ++trial) {
        for (int wait = 0; !t.TrialActive() && wait < 500; ++wait) {
            t.BeginFrame(1, true);
            EXPECT_FALSE(t.Choose(Tunable::TerrainReplay, true, false));
        }
        ASSERT_TRUE(t.TrialActive());
        for (uint32_t i = 1; i < DeviceTuner::kBlock * DeviceTuner::kBlocks; ++i) {
            t.BeginFrame(1, true);
            const bool replay = t.Choose(Tunable::TerrainReplay, true, false);
            if (const auto sample = t.Sample())
                t.Observe(sample, replay ? 0.6 : 1.0);
        }
        EXPECT_EQ(t.Decided(Tunable::TerrainReplay), trial == 1);
    }
    EXPECT_TRUE(t.Value(Tunable::TerrainReplay));
    EXPECT_FALSE(t.Choose(Tunable::TerrainReplay, false, false));
}

TEST(DeviceTuner, TerrainReplayCanLoseWithoutChangingPrepass) {
    DeviceTuner t;
    t.SetDevice("gpu");
    t.Load("gpu|0|terrain-prepass=1\n");
    for (int i = 0; i < 500; ++i) {
        t.BeginFrame(1, true);
        const bool replay = t.Choose(Tunable::TerrainReplay, true, true);
        if (const auto sample = t.Sample())
            t.Observe(sample, replay ? 2.5 : 1.0);
    }
    ASSERT_TRUE(t.Decided(Tunable::TerrainReplay));
    EXPECT_FALSE(t.Value(Tunable::TerrainReplay));
    DeviceTuner fresh;
    fresh.SetDevice("gpu");
    fresh.Load(t.Save());
    EXPECT_TRUE(fresh.Choose(Tunable::TerrainPrepass, true, false));
    EXPECT_FALSE(fresh.Choose(Tunable::TerrainReplay, true, true));
}

TEST(DeviceTuner, PicksTheFasterPath) {
    // The alternative is clearly faster: two agreeing trials switch to it.
    Sim s;
    s.tuner.SetDevice("dev");
    for (int i = 0; i < 3000; i++)
        s.Frame(1, false, 5.0, 7.0, 0.2);
    EXPECT_TRUE(s.tuner.Decided(Tunable::TerrainPrepass)) << "decides when one path is faster";
    EXPECT_TRUE(s.tuner.Value(Tunable::TerrainPrepass)) << "picks the faster (on) path";
}

TEST(DeviceTuner, ConfirmsOrDropsTheDefault) {
    // The default is faster: it is confirmed, never switched.
    Sim s;
    s.tuner.SetDevice("dev");
    for (int i = 0; i < 3000; i++)
        s.Frame(1, true, 7.0, 5.0, 0.2);
    EXPECT_TRUE(s.tuner.Decided(Tunable::TerrainPrepass)) << "confirms a faster default";
    EXPECT_FALSE(s.tuner.Value(Tunable::TerrainPrepass)) << "switches off when off is faster";
}

TEST(DeviceTuner, NoiseKeepsTheDefault) {
    // Equal cost with noise: never leaves the default.
    Sim s;
    s.tuner.SetDevice("dev");
    for (int i = 0; i < 6000; i++)
        s.Frame(1, true, 6.0, 6.0, 0.5);
    EXPECT_TRUE(s.tuner.Value(Tunable::TerrainPrepass)) << "noise does not switch away from the default";
}

TEST(DeviceTuner, UnstableViewsDoNotDecide) {
    // A camera that never holds still: no trial completes, default kept,
    // and during trials the path alternates only while stable.
    Sim s;
    s.tuner.SetDevice("dev");
    for (int i = 0; i < 3000; i++)
        s.Frame(static_cast<uint64_t>(i / 10), false, 5.0, 7.0, 0.1);
    EXPECT_FALSE(s.tuner.Decided(Tunable::TerrainPrepass)) << "unstable view does not decide";
    EXPECT_FALSE(s.tuner.Value(Tunable::TerrainPrepass)) << "unstable view keeps the default";
}

TEST(DeviceTuner, UnmeasurableFramesAreNotTried) {
    // Unmeasurable frames (no timestamps / another trial) never test.
    Sim s;
    s.tuner.SetDevice("dev");
    bool flipped = false;
    for (int i = 0; i < 2000; i++)
        flipped |= s.Frame(1, false, 5.0, 7.0, 0.1, false);
    EXPECT_FALSE(flipped) << "no alternate path on unmeasurable frames";
}

TEST(DeviceTuner, UnsupportedPathsAreNeverTried) {
    // Unsupported alternative: always the fallback.
    DeviceTuner t;
    t.SetDevice("dev");
    bool any = false;
    for (int i = 0; i < 500; i++) {
        t.BeginFrame(1, true);
        any |= t.Choose(Tunable::TerrainPrepass, false, false);
    }
    EXPECT_FALSE(any) << "unsupported path is never selected";
}

TEST(DeviceTuner, UnsupportedPathsIgnoreStoredDecisions) {
    // Unsupported paths must remain off even with an on-by-default policy
    // or a cached positive decision from a previous driver/renderer path.
    DeviceTuner t;
    t.SetDevice("dev");
    t.SetBucket(3);
    t.Load("dev|3|terrain-prepass=1\ndev|3|world-fill=1\n");
    t.BeginFrame(1, true);
    EXPECT_FALSE(t.Choose(Tunable::TerrainPrepass, false, true))
        << "unsupported path ignores stored on decision";
    EXPECT_FALSE(t.Value(Tunable::TerrainPrepass)) << "unsupported path reports off";
    EXPECT_FALSE(t.TrialActive()) << "unsupported path is not measured";
    EXPECT_FALSE(t.Sample());
    t.BeginFrame(1, true);
    EXPECT_TRUE(t.Choose(Tunable::TerrainPrepass, true, false))
        << "stored decision retained for supported path";
    EXPECT_THAT(t.Save(), testing::Not(testing::HasSubstr("world-fill")))
        << "obsolete fill decision discarded";
}

TEST(DeviceTuner, LosingSupportAbortsTheTrial) {
    DeviceTuner t;
    t.SetDevice("dev");
    t.BeginFrame(1, true);
    EXPECT_FALSE(t.Choose(Tunable::TerrainPrepass, false, true)) << "unsupported path ignores on default";
    TunerSample pending;
    for (int i = 0; i < 100 && !pending; ++i) {
        t.BeginFrame(1, true);
        t.Choose(Tunable::TerrainPrepass, true, true);
        pending = t.Sample();
    }
    EXPECT_TRUE(t.TrialActive()) << "trial has a pending sample";
    EXPECT_TRUE(bool(pending));
    t.BeginFrame(1, true);
    EXPECT_FALSE(t.Choose(Tunable::TerrainPrepass, false, true)) << "becoming unsupported turns path off";
    EXPECT_FALSE(t.TrialActive()) << "unsupported frame aborts active trial";
    EXPECT_FALSE(t.Sample());
    EXPECT_FALSE(t.Observe(pending, 1.0)) << "late result from aborted trial is ignored";
}

TEST(DeviceTuner, DecisionsArePerDeviceAndResolution) {
    // Persistence: decision is stored per device and resolution bucket and
    // other devices' lines survive a save.
    Sim s;
    s.tuner.SetDevice("devA");
    s.tuner.SetBucket(3);
    s.tuner.Load("devB|3|terrain-prepass=1\n");
    for (int i = 0; i < 3000; i++)
        s.Frame(1, true, 7.0, 5.0, 0.1);
    const std::string saved = s.tuner.Save();
    EXPECT_THAT(saved, testing::HasSubstr("devB|3|terrain-prepass=1")) << "other devices preserved";
    EXPECT_THAT(saved, testing::HasSubstr("devA|3|terrain-prepass=0")) << "own decision stored";
    DeviceTuner fresh;
    fresh.SetDevice("devA");
    fresh.SetBucket(3);
    fresh.Load(saved);
    fresh.BeginFrame(9, true);
    EXPECT_FALSE(fresh.Choose(Tunable::TerrainPrepass, true, true))
        << "stored decision applied on next launch";
    DeviceTuner other;
    other.SetDevice("devA");
    other.SetBucket(5);
    other.Load(saved);
    other.BeginFrame(9, true);
    EXPECT_TRUE(other.Choose(Tunable::TerrainPrepass, true, true))
        << "other resolution bucket uses its own default";
}

TEST(DeviceTuner, NeedsTimingsToDecide) {
    // Late or missing readbacks abandon the trial without deciding.
    DeviceTuner t;
    t.SetDevice("dev");
    for (int i = 0; i < 1000; i++) {
        t.BeginFrame(1, true);
        t.Choose(Tunable::TerrainPrepass, true, false);
    }
    EXPECT_FALSE(t.Decided(Tunable::TerrainPrepass)) << "no decision without timings";
    EXPECT_FALSE(t.Observe(TunerSample{12345, 0}, 1.0)) << "stale sample rejected";
}

TEST(DeviceTuner, ResolutionBuckets) {
    using perlin::gpu::DepthPyramidPlan;
    EXPECT_NE(DeviceTuner::BucketFor(3440, 1440), DeviceTuner::BucketFor(2560, 1920))
        << "equal area different aspect ratio";
    EXPECT_NE(DeviceTuner::BucketFor(5120, 1440), DeviceTuner::BucketFor(3440, 1440))
        << "32:9 and 21:9 distinct";
}

TEST(DeviceTuner, WideDepthPyramids) {
    using perlin::gpu::DepthPyramidPlan;
    for (const auto& size : {std::pair{3440u, 1440u}, std::pair{5120u, 1440u}, std::pair{7680u, 2160u},
                             std::pair{3441u, 1441u}}) {
        DepthPyramidPlan plan;
        EXPECT_TRUE(DepthPyramidPlan::Build(size.first, size.second, 128ull * 1024 * 1024, plan))
            << "wide depth pyramid fits";
        uint64_t w = size.first, h = size.second, total = 0;
        for (uint32_t i = 0; i < plan.levels; ++i) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            EXPECT_EQ(plan.offsets[i], total) << "wide mip offset exact";
            total += w * h;
        }
        EXPECT_EQ(w, 1) << "wide mip chain complete";
        EXPECT_EQ(h, 1);
        EXPECT_EQ(total, plan.floats);
        EXPECT_FALSE(DepthPyramidPlan::Build(size.first, size.second, total * sizeof(float) - 1, plan))
            << "respect device buffer limit";
    }
}

TEST(DeviceTuner, TwoDepthBatchesCoverTheWholeViewport) {
    using perlin::gpu::DepthPyramidPlan;
    for (auto [w, h] : {std::pair{255u, 243u}, std::pair{1920u, 1080u}, std::pair{2560u, 1440u},
                        std::pair{2048u, 2048u}, std::pair{2049u, 2048u}, std::pair{3840u, 2160u}}) {
        DepthPyramidPlan plan;
        ASSERT_TRUE(DepthPyramidPlan::Build(w, h, 128ull << 20, plan));
        const auto full = plan;
        plan.LimitToTwoBatches();
        const auto cells = ((w + 255) / 256) * ((h + 255) / 256);
        if (cells > 64 || full.levels <= 8) {
            EXPECT_EQ(plan.levels, full.levels);
            EXPECT_EQ(plan.floats, full.floats);
        } else {
            EXPECT_EQ(plan.levels, 8u);
            EXPECT_EQ(plan.floats, plan.offsets[7] + cells);
            EXPECT_LT(plan.floats, full.floats);
        }
    }
}

TEST(DeviceTuner, BadDepthPyramidsAreRejected) {
    using perlin::gpu::DepthPyramidPlan;
    DepthPyramidPlan rejected;
    EXPECT_FALSE(DepthPyramidPlan::Build(0, 1440, 1ull << 40, rejected)) << "zero-size surface rejected";
    EXPECT_FALSE(DepthPyramidPlan::Build(0xffffffffu, 0xffffffffu, 1ull << 40, rejected))
        << "overflow rejected";
    EXPECT_NE(DeviceTuner::BucketFor(1920, 1080), DeviceTuner::BucketFor(3840, 2160))
        << "1080p and 4K differ";
    EXPECT_EQ(DeviceTuner::BucketFor(1920, 1080), DeviceTuner::BucketFor(1920, 1200))
        << "similar sizes share a bucket";
}

TEST(DeviceTuner, HudDirectChoiceStaysOnItsOwnDevice) {
    DeviceTuner tuner;
    tuner.SetDevice("adapter");
    tuner.SetBucket(2);
    for (int frame = 0; frame < 1200; ++frame) {
        tuner.BeginFrame(44, true);
        const bool indirect = tuner.Choose(Tunable::HudIndirect, true, true);
        if (auto sample = tuner.Sample())
            tuner.Observe(sample, indirect ? 3.0 : 2.0);
    }
    ASSERT_TRUE(tuner.Decided(Tunable::HudIndirect));
    EXPECT_FALSE(tuner.Value(Tunable::HudIndirect));
    DeviceTuner fresh;
    fresh.SetDevice("adapter");
    fresh.SetBucket(2);
    fresh.Load(tuner.Save());
    EXPECT_FALSE(fresh.Choose(Tunable::HudIndirect, true, true));
    fresh.SetDevice("different");
    EXPECT_TRUE(fresh.Choose(Tunable::HudIndirect, true, true));
}

TEST(DeviceTuner, PackedDepthPreservesEveryHigherLevel) {
    using perlin::gpu::DepthPyramidPlan;
    for (unsigned w : {8u, 9u, 1920u, 2560u, 3840u}) {
        for (unsigned h : {8u, 17u, 1080u, 2160u}) {
            DepthPyramidPlan plan;
            ASSERT_TRUE(DepthPyramidPlan::Build(w, h, 128ull << 20, plan));
            plan.LimitToTwoBatches();
            const auto before = plan;
            ASSERT_TRUE(plan.PackCorners());
            EXPECT_EQ(plan.offsets[1], 9u);
            EXPECT_EQ(plan.levels, before.levels);
            EXPECT_EQ(plan.floats, before.floats - before.offsets[1] + 9);
            for (unsigned level = 1; level < plan.levels; ++level)
                EXPECT_EQ(plan.floats - plan.offsets[level], before.floats - before.offsets[level]);
        }
    }
}

TEST(DeviceTuner, EntityTimingIncludesCpuPreparationAndHonorsFallback) {
    DeviceTuner tuner;
    tuner.SetDevice("shared-memory");
    tuner.SetBucket(3);
    for (int frame = 0; frame < 1200; ++frame) {
        tuner.BeginFrame(78, true);
        const bool compute = tuner.Choose(Tunable::EntityCompute, true, false);
        if (auto sample = tuner.Sample()) {
            tuner.SetEntityPrep(sample, compute ? 0.1 : 1.0);
            tuner.Observe(sample, compute ? 2.2 : 2.0);
        }
    }
    EXPECT_TRUE(tuner.Decided(Tunable::EntityCompute));
    EXPECT_TRUE(tuner.Value(Tunable::EntityCompute));
    EXPECT_FALSE(tuner.Choose(Tunable::EntityCompute, false, true));
    DeviceTuner fresh;
    fresh.SetDevice("shared-memory");
    fresh.SetBucket(3);
    fresh.Load(tuner.Save());
    EXPECT_TRUE(fresh.Choose(Tunable::EntityCompute, true, false));
    fresh.SetBucket(4);
    EXPECT_FALSE(fresh.Choose(Tunable::EntityCompute, true, false));
}
