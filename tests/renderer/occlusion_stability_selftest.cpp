#include "client/systems/renderer/gpu/terrain/OcclusionTuner.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainCrossover.hpp"

#include <gtest/gtest.h>

using namespace perlin::gpu;

TEST(OcclusionStability, SettlesOnTheFasterMode) {
    OcclusionScene scene;
    scene.width = 1280;
    scene.height = 720;
    scene.radius = 8;
    scene.adaptive = true;
    scene.work = 1000000;
    for (bool wins : {false, true}) {
        OcclusionTuner tuner;
        unsigned samples = 0;
        for (int frame = 0; frame < 45; ++frame) {
            bool enabled = tuner.Select(scene, true, true);
            if (auto id = tuner.Sample()) {
                ++samples;
                if (id.index == 0)
                    tuner.Observe({{id.generation, 7}, 0.001}); // future sample
                tuner.Observe({id, enabled ? 6.0 : wins ? 3.0 : 6.1});
            }
        }
        EXPECT_EQ(samples, 8);
        auto moved = scene;
        for (int frame = 0; frame < 1500; ++frame) {
            moved.camera[0] += .1f;
            moved.meshEpoch++;
            moved.work = 950000 + (frame % 100) * 1000;
            EXPECT_EQ(tuner.Select(moved, true, true), !wins);
            EXPECT_FALSE(tuner.Sample());
            EXPECT_FALSE(tuner.Busy());
            if (frame % 29 == 0)
                tuner.CancelTrial();
        }
        moved.width = 1920;
        EXPECT_TRUE(tuner.Select(moved, true, true));
        tuner.Reset();
        EXPECT_TRUE(tuner.Select(scene, true, true));
    }
    OcclusionTuner interrupted;
    for (int frame = 0; frame < 18; ++frame)
        interrupted.Select(scene, true, true);
    EXPECT_TRUE(interrupted.Busy());
    auto next = scene;
    next.camera[0] += 1;
    for (int frame = 0; frame < 100; ++frame) {
        EXPECT_TRUE(interrupted.Select(next, true, true));
        EXPECT_FALSE(interrupted.Sample());
    }
    // Allow cooldown to end and ensure a full trial still has time to finish.
    unsigned samples = 0;
    for (int frame = 0; frame < 150; ++frame) {
        const bool enabled = interrupted.Select(next, true, true);
        if (auto sample = interrupted.Sample()) {
            ++samples;
            interrupted.Observe({sample, enabled ? 8.0 : 4.0});
        }
    }
    EXPECT_EQ(samples, 8);
    EXPECT_FALSE(interrupted.Select(next, true, true));
    TerrainCrossover crossover;
    TerrainTimingKey key;
    key.sections = 700;
    for (int frame = 0; frame < 60; ++frame) {
        const bool cpu = crossover.Select(key, true, false);
        if (auto sample = crossover.Sample())
            crossover.Observe({sample, 1.0, cpu ? 5.1 : 5.0});
    }
    for (int frame = 0; frame < 1500; ++frame) {
        key.camera[0] += 0.1f;
        key.meshEpoch++;
        EXPECT_FALSE(crossover.Select(key, true, false));
        EXPECT_FALSE(crossover.Sample());
    }
}

// How it runs on Intel's integrated chips: off, until the comparison shows that it helps.
TEST(OcclusionStability, StaysOffUntilItIsProven) {
    OcclusionScene scene;
    scene.width = 1920;
    scene.height = 1080;
    scene.radius = 8;
    scene.work = 1000000;
    for (const double skipping : {3.0, 4.8, 6.0}) {
        OcclusionTuner tuner;
        EXPECT_FALSE(tuner.Undecided());
        bool last = true;
        for (int frame = 0; frame < 40; ++frame) {
            last = tuner.Select(scene, true, false);
            EXPECT_TRUE(frame > 12 || !last);
            if (auto id = tuner.Sample()) {
                EXPECT_TRUE(tuner.Undecided());
                tuner.Observe({id, last ? skipping : 5.0});
            }
        }
        EXPECT_EQ(last, skipping == 3.0) << skipping;
        EXPECT_FALSE(tuner.Undecided()) << "a still view may be reused again";
        EXPECT_FALSE(tuner.Select(scene, false, false)) << "nothing to skip in this view";
        EXPECT_FALSE(tuner.Undecided());
    }
}
