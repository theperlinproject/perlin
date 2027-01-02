#include "client/systems/javashaders/FrameTracker.hpp"

#include <gtest/gtest.h>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace perlin;
using namespace perlin::jshader;

namespace {

    FrameParams Params(float t, double x = 0, double y = 64, double z = 0) {
        FrameParams p{};
        for (int i = 0; i < 4; i++) {
            p.view[i * 5] = 1.0f;
            p.projection[i * 5] = 1.0f;
        }
        p.projection[10] = -1.002f;
        p.projection[11] = -1.0f;
        p.projection[14] = -0.2f;
        p.projection[15] = 0.0f;
        p.cameraPosition[0] = x;
        p.cameraPosition[1] = y;
        p.cameraPosition[2] = z;
        p.timeSeconds = t;
        p.renderDistance = 8;
        p.worldTick = -1;
        p.worldDay = -1;
        p.sky.rainBrightness = 1.0f;
        std::snprintf(p.biome, sizeof(p.biome), "minecraft:plains");
        return p;
    }

    TEST(FrameTracker, History) {
        FrameTracker tracker;
        PipelineConfig cfg;
        FrameTracker::Scene scene;
        FrameState a, b;
        tracker.Update(Params(1.0f, 10, 64, 5), cfg, scene, a);
        EXPECT_EQ(a.previousCameraPosition[0], 10) << "first frame prev camera is current";
        EXPECT_EQ(a.previousCameraPosition[2], 5);
        EXPECT_EQ(std::memcmp(a.prevModelView, a.modelView, sizeof(a.modelView)), 0)
            << "first frame prev matrix is current";
        tracker.Update(Params(1.05f, 12, 64, 5), cfg, scene, b);
        EXPECT_EQ(b.previousCameraPosition[0], 10) << "second frame keeps previous camera";
        EXPECT_EQ(std::memcmp(b.prevModelView, a.modelView, sizeof(a.modelView)), 0)
            << "second frame prev matrix is last frame";
        EXPECT_NEAR(b.frameTime, 0.05f, 1e-4f) << "frame time is delta";
        EXPECT_EQ(b.cameraPosition[0], 12) << "camera position copied";
        FrameParams jump = Params(1.1f, 1000, 64, 5);
        jump.teleported = true;
        jump.cameraNear = 0.075f;
        jump.cameraFar = 1500.0f;
        tracker.Update(jump, cfg, scene, b);
        EXPECT_EQ(b.previousCameraPosition[0], 1000) << "teleport discards old camera history";
        EXPECT_NEAR(b.nearPlane, jump.cameraNear, 1e-4f) << "clip range matches camera";
        EXPECT_NEAR(b.farPlane, jump.cameraFar, 1e-4f);
        tracker.ForgetHistory();
        tracker.Update(Params(1.2f, 1001, 64, 5), cfg, scene, b);
        EXPECT_EQ(b.previousCameraPosition[0], 1001) << "aborted frame history is not reused";
    }

    TEST(FrameTracker, RenderEyeIncludesFractionalMotionBetweenTicks) {
        FrameTracker tracker;
        PipelineConfig cfg;
        FrameTracker::Scene scene;
        FrameState frame;
        auto params = Params(1, 16777216, 64, -16777216);
        params.hasRelativeViewProjection = true;
        for (int i = 0; i < 4; ++i)
            params.relativeView[i * 5] = 1;
        params.relativeView[12] = 0.125f;
        params.cameraRest[0] = 0.25f;
        params.cameraRest[2] = -0.25f;
        tracker.Update(params, cfg, scene, frame);
        EXPECT_DOUBLE_EQ(frame.cameraPosition[0], 16777216.25);
        EXPECT_DOUBLE_EQ(frame.cameraPosition[2], -16777216.25);
        EXPECT_FLOAT_EQ(frame.modelView[12], 0.125f);
        params.cameraRest[0] = 0.375f;
        tracker.Update(params, cfg, scene, frame);
        EXPECT_DOUBLE_EQ(frame.previousCameraPosition[0], 16777216.25);
        EXPECT_DOUBLE_EQ(frame.cameraPosition[0], 16777216.375);
        params.teleported = true;
        tracker.Update(params, cfg, scene, frame);
        EXPECT_DOUBLE_EQ(frame.previousCameraPosition[0], frame.cameraPosition[0]);
    }

    TEST(FrameTracker, Smoothing) {
        FrameTracker tracker;
        PipelineConfig cfg;
        cfg.wetnessHalflife = 10.0f;
        cfg.drynessHalflife = 10.0f;
        FrameTracker::Scene scene;
        FrameState s;
        FrameParams p = Params(0.0f);
        p.sky.rainBrightness = 1.0f;
        tracker.Update(p, cfg, scene, s);
        EXPECT_EQ(s.wetness, 0.0f) << "starts dry";
        p = Params(1.0f);
        p.sky.rainBrightness = 0.0f;
        tracker.Update(p, cfg, scene, s);
        EXPECT_EQ(s.rainStrength, 1.0f) << "rain strength follows brightness";
        EXPECT_GT(s.wetness, 0.0f) << "wetness approaches rain gradually";
        EXPECT_LT(s.wetness, 1.0f);
        float last = s.wetness;
        for (int i = 2; i < 40; i++) {
            p = Params(static_cast<float>(i));
            p.sky.rainBrightness = 0.0f;
            tracker.Update(p, cfg, scene, s);
            EXPECT_GE(s.wetness, last) << "wetness monotonic while raining";
            last = s.wetness;
        }
        EXPECT_GT(last, 0.9f) << "wetness converges";
    }

    TEST(FrameTracker, EyeBrightness) {
        FrameTracker tracker;
        PipelineConfig cfg;
        FrameTracker::Scene scene;
        scene.noSkyLight = true;
        FrameState s;
        FrameParams p = Params(0.0f);
        p.eyeBlockLight = 20;
        p.eyeSkyLight = 15;
        tracker.Update(p, cfg, scene, s);
        EXPECT_EQ(s.eyeBrightness[0], 240) << "block light clamped to 15";
        EXPECT_EQ(s.eyeBrightness[1], 0) << "no sky light dimension zeroes sky";
        EXPECT_EQ(s.eyeBrightnessSmooth[0], 240) << "first frame is not smoothed";
    }

    TEST(FrameTracker, Fog) {
        FrameTracker tracker;
        PipelineConfig cfg;
        FrameTracker::Scene scene;
        FrameState s;
        FrameParams p = Params(0.0f);
        tracker.Update(p, cfg, scene, s);
        EXPECT_NEAR(s.fogEnd, 1024.0f, 1e-4f) << "clear overworld fog";
        EXPECT_EQ(s.fogStart, 0.0f);
        p = Params(0.1f);
        p.sky.rainBrightness = 0.0f;
        tracker.Update(p, cfg, scene, s);
        EXPECT_NEAR(s.fogEnd, 768.0f, 1e-4f) << "rain pulls fog in";
        EXPECT_NEAR(s.fogStart, -160.0f, 1e-4f);
        p = Params(0.2f);
        p.cameraMedium = 1;
        tracker.Update(p, cfg, scene, s);
        EXPECT_EQ(s.fogMode, 0x0801) << "underwater uses exp2 fog";
        EXPECT_EQ(s.isEyeInWater, 1);
        float early = s.fogEnd;
        for (int i = 0; i < 400; i++) {
            p = Params(0.2f + 0.2f * static_cast<float>(i + 1));
            p.cameraMedium = 1;
            tracker.Update(p, cfg, scene, s);
        }
        EXPECT_GT(s.fogEnd, early) << "water vision improves over time";
        p = Params(1000.0f);
        tracker.Update(p, cfg, scene, s);
        p = Params(1000.1f);
        p.cameraMedium = 1;
        tracker.Update(p, cfg, scene, s);
        EXPECT_LT(s.fogEnd, early + 1.0f) << "water vision resets after leaving water";
        scene.nether = true;
        p = Params(1001.0f);
        tracker.Update(p, cfg, scene, s);
        EXPECT_EQ(s.fogMode, 0x2601);
        EXPECT_TRUE(s.dimensionNether);
        EXPECT_EQ(s.dimensionId, -1);
        EXPECT_EQ(s.heavyFog, 1.0f);
        scene.nether = false;
        scene.end = true;
        tracker.Update(p, cfg, scene, s);
        EXPECT_TRUE(s.dimensionEnd) << "end dimension flags";
        EXPECT_EQ(s.dimensionId, 1);
    }

    TEST(FrameTracker, Sun) {
        FrameTracker tracker;
        PipelineConfig cfg;
        FrameTracker::Scene scene;
        FrameState s;
        FrameParams p = Params(0.0f);
        p.sky.sunAngle = 0.0f;
        tracker.Update(p, cfg, scene, s);
        EXPECT_NEAR(s.sunAngle, 0.25f, 1e-4f) << "sun angle zero maps to noon";
        EXPECT_EQ(s.worldTime, 6000);
        EXPECT_GT(tracker.ShadowLightWorld().y, 0.99f) << "daytime shadow light points up";
        p.worldTick = 24000 * 3 + 1234;
        p.worldDay = 3;
        tracker.Update(p, cfg, scene, s);
        EXPECT_EQ(s.worldTime, 1234) << "explicit world time wins";
        EXPECT_EQ(s.worldDay, 3);
        scene.nether = true;
        tracker.Update(Params(0.0f), cfg, scene, s);
        EXPECT_NEAR(s.sunAngle, 0.75f, 1e-4f) << "nether has fixed sun";
    }

    TEST(FrameTracker, ShadowReuse) {
        FrameTracker tracker;
        PipelineConfig cfg;
        cfg.shadowEnabled = true;
        cfg.shadowIntervalSize = 2.0f;
        cfg.shadowDistance = 100.0f;
        cfg.shadowNearPlane = -100.0f;
        cfg.shadowFarPlane = 100.0f;
        FrameTracker::Scene scene;
        FrameState s;
        FrameTracker::ShadowInputs in;
        in.interval = 2;
        in.depthReady = true;
        in.frameStamp = 1;
        FrameParams p = Params(0.0f, 0.3, 64, 0.3);
        tracker.Update(p, cfg, scene, s);
        auto first = tracker.UpdateShadows(p, cfg, s, in);
        EXPECT_FALSE(first.reuse) << "first shadow frame renders";
        EXPECT_FALSE(first.partial);
        p = Params(0.05f, 0.5, 64, 0.3);
        tracker.Update(p, cfg, scene, s);
        auto second = tracker.UpdateShadows(p, cfg, s, in);
        EXPECT_FALSE(second.reuse) << "moving camera invalidates the full map";
        in.cacheMatchesMeshes = true;
        EXPECT_FALSE(tracker.UpdateShadows(p, cfg, s, in).reuse) << "animated casters still draw";
        cfg.shadowEntities = cfg.shadowPlayer = cfg.shadowBlockEntities = false;
        EXPECT_TRUE(tracker.UpdateShadows(p, cfg, s, in).reuse);
        in.cacheMatchesMeshes = false;
        EXPECT_FALSE(tracker.UpdateShadows(p, cfg, s, in).reuse);
        in.frameStamp = 2;
        auto third = tracker.UpdateShadows(p, cfg, s, in);
        EXPECT_FALSE(third.reuse) << "interval boundary renders";
        in.frameStamp = 1;
        p = Params(0.1f, 40, 64, 0.3);
        tracker.Update(p, cfg, scene, s);
        auto distantUpdate = tracker.UpdateShadows(p, cfg, s, in);
        EXPECT_FALSE(distantUpdate.reuse) << "large movement forces render";
        tracker.ForgetShadow();
        p = Params(0.15f, 40, 64, 0.3);
        tracker.Update(p, cfg, scene, s);
        auto forgotten = tracker.UpdateShadows(p, cfg, s, in);
        EXPECT_FALSE(forgotten.reuse) << "forgotten shadow renders";
        EXPECT_FALSE(forgotten.partial);
        FrameTracker::ShadowInputs partial = in;
        partial.interval = 1;
        partial.cacheUsable = true;
        partial.cacheMatchesMeshes = true;
        auto kept = tracker.UpdateShadows(p, cfg, s, partial);
        EXPECT_TRUE(kept.partial) << "stable camera uses partial cache";
        EXPECT_FALSE(kept.reuse);
        partial.cacheMatchesMeshes = false;
        auto stale = tracker.UpdateShadows(p, cfg, s, partial);
        EXPECT_FALSE(stale.partial) << "changed meshes invalidate partial reuse";
        partial.cacheMatchesMeshes = true;
        partial.depthReady = false;
        auto nodepth = tracker.UpdateShadows(p, cfg, s, partial);
        EXPECT_FALSE(nodepth.partial) << "missing depth disables reuse";
        EXPECT_FALSE(nodepth.reuse);
    }
}

TEST(FrameTracker, OrbitDoesNotMoveTheLightSource) {
    FrameTracker tracker;
    FrameState state;
    for (float offset : {-4.0f, 4.0f, 0.0f}) {
        auto frame = Params(0, 8 + offset, 64 + offset, 32);
        frame.relativeEyePosition[0] = frame.relativeEyePosition[1] = offset;
        tracker.Update(frame, PipelineConfig{}, FrameTracker::Scene{}, state);
        EXPECT_FLOAT_EQ(state.eyeAltitude, 64);
        EXPECT_DOUBLE_EQ(state.cameraPosition[0] - state.relativeEyePosition[0], 8);
    }
}
