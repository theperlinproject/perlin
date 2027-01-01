#include "util/AndroidFrameBudget.hpp"
#include "util/AndroidFramePacing.hpp"

#include <gtest/gtest.h>

TEST(AndroidFrameBudget, InputOnlyWaitsForTheSlotBeingReused) {
    using perlin::platform::AndroidInputSlot;
    EXPECT_EQ(AndroidInputSlot(0, 2), 0u);
    EXPECT_EQ(AndroidInputSlot(1, 2), 0u);
    EXPECT_EQ(AndroidInputSlot(2, 2), 1u);
    EXPECT_EQ(AndroidInputSlot(3, 2), 2u);
    EXPECT_EQ(AndroidInputSlot(5, 3), 3u);
    EXPECT_EQ(AndroidInputSlot(9, 1), 9u);
    EXPECT_EQ(AndroidInputSlot(9, 0), 0u);
    EXPECT_EQ(AndroidInputSlot(0x100000002ull, 2), 0x100000001ull);
}

TEST(AndroidFrameBudget, FrameCapSlider) {
    using namespace perlin::platform;
    for (int cap : androidFrameCaps)
        ASSERT_EQ(AndroidFrameCap(AndroidFrameCapPosition(cap)), cap);
    EXPECT_EQ(AndroidFrameCap(1), 0);
    EXPECT_EQ(AndroidFrameCapPosition(0), 1);
    EXPECT_EQ(AndroidFrameCap(AndroidFrameCapPosition(144)), 144);
    EXPECT_EQ(AndroidFrameCap(AndroidFrameCapPosition(288)), 288);
    for (int hz : {60, 90, 120, 144, 165, 240}) {
        for (int cap : {0, 30, 60, 72, 90, 120, 140, 144, 288}) {
            DisplayCadence cadence;
            int frames = 0;
            for (int i = 0; i < hz * 60; ++i) {
                const auto pulse = static_cast<uint32_t>(1000000000LL * i / hz);
                if (cadence.Accept(pulse, cap))
                    ++frames;
            }
            ASSERT_EQ(frames, 60 * (cap ? std::min(cap, hz) : hz));
        }
    }
}

TEST(AndroidFrameBudget, DisplayCadence) {
    using namespace perlin::platform;
    DisplayCadence display;
    EXPECT_TRUE(display.Accept(0, 72));
    EXPECT_FALSE(display.Accept(6944444, 72));
    EXPECT_TRUE(display.Accept(13888889, 72));
    EXPECT_TRUE(display.Accept(400000000, 72));
    EXPECT_FALSE(display.Accept(406944444, 72));
    EXPECT_TRUE(display.Accept(413888889, 144));
    EXPECT_TRUE(display.Accept(420833333, 0));
}

TEST(AndroidFrameBudget, CadenceIsEvenOnRealPanels) {
    using namespace perlin::platform;
    for (const double hz : {59.94, 60.3, 119.88, 120.05, 120.3}) {
        const int expected = hz > 100 ? 2 : 1;
        DisplayCadence cadence;
        int pulses = 0;
        for (int i = 0; i < 20000; ++i) {
            const double jitter = i % 3 == 0 ? 60000.0 : i % 3 == 1 ? -60000.0 : 0.0;
            const auto pulse = static_cast<uint32_t>(static_cast<uint64_t>(1e9 * (i + 1) / hz + jitter));
            ++pulses;
            if (!cadence.Accept(pulse, 60))
                continue;
            if (i > 0) {
                ASSERT_EQ(pulses, expected) << hz << " Hz, pulse " << i;
            }
            pulses = 0;
        }
    }
}

TEST(AndroidFrameBudget, DynamicResolution) {
    using namespace perlin::platform;
    AndroidFrameBudget budget;
    const auto sample = [&](int frames, float dt, int cap = 0) {
        int result = 0;
        for (int i = 0; i < frames; ++i)
            result = budget.Update(true, dt, cap);
        return result;
    };
    EXPECT_EQ(sample(120, 0.016f), 50);
    EXPECT_EQ(sample(1, 2.0f), 50);
    EXPECT_EQ(sample(20, 0.050f, 20), 50);
    budget.Update(false, 0, 0);
    EXPECT_EQ(sample(20, 0.083f), 40);
    EXPECT_EQ(sample(20, 0.083f), 33);
    EXPECT_EQ(sample(60, 0.050f), 33);
    EXPECT_EQ(sample(200, 0.016f), 33);
    EXPECT_EQ(sample(100, 0.016f), 40);
    EXPECT_EQ(sample(300, 0.016f), 50);
    EXPECT_NE(sample(60, 0.050f), 50);
    EXPECT_EQ(budget.Update(false, 0, 0), 50);
    EXPECT_EQ(sample(120, 0.050f, 20), 50);
}

TEST(AndroidFrameBudget, NativeResolution) {
    using namespace perlin::platform;
    AndroidFrameBudget budget;
    const auto sample = [&](int frames, float dt, int cap = 0) {
        int result = 0;
        for (int i = 0; i < frames; ++i)
            result = budget.Update(true, dt, cap);
        return result;
    };

    static_assert(AndroidFrameBudget::Available(100, false, false));
    static_assert(AndroidFrameBudget::Available(50, false, false));
    static_assert(!AndroidFrameBudget::Available(75, false, false));
    static_assert(!AndroidFrameBudget::Available(100, true, false));
    static_assert(!AndroidFrameBudget::Available(100, false, true));
    const auto native = [&](int frames, float dt, int cap = 0) {
        int result = 0;
        for (int i = 0; i < frames; ++i)
            result = budget.Update(true, dt, cap, 100);
        return result;
    };
    EXPECT_EQ(native(120, 0.05f, 20), 100);
    EXPECT_EQ(native(1, 0.5f), 100);
    EXPECT_EQ(native(20, 0.05f), 100);
    EXPECT_EQ(native(12, 0.05f), 85);
    EXPECT_EQ(native(32, 0.05f), 70);
    EXPECT_EQ(native(120, 0.05f), 50);
    EXPECT_EQ(native(1400, 0.016f), 100);
    EXPECT_EQ(native(40, 0.05f), 85);
    EXPECT_EQ(budget.Update(false, 0, 0, 75), 75);
    EXPECT_EQ(native(1, 0.016f), 100);
    EXPECT_EQ(sample(1, 0.016f), 50);
}

TEST(AndroidFrameBudget, UploadBudget) {
    using namespace perlin::platform;

    int uploaded = 0;
    for (int i = 0; i < 21; ++i) {
        const int next = AtlasBatchEnd(uploaded, 1296, 16);
        ASSERT_GT(next, uploaded);
        ASSERT_LE(next - uploaded, 64);
        ASSERT_LE(next, 1296);
        uploaded = next;
    }
    EXPECT_EQ(uploaded, 1296);
    EXPECT_EQ(AtlasBatchEnd(0, 130, 128), 4);
    EXPECT_EQ(AtlasBatchEnd(0, 10, 1024), 1);
    EXPECT_EQ(AtlasBatchEnd(0, 0, 16), 0);
    EXPECT_EQ(LimitAtlasReserve(1296, 1792, 16), 1792);
    EXPECT_EQ(LimitAtlasReserve(1296, 1792, 256), 1344);
    EXPECT_EQ(LimitAtlasReserve(2000, 2048, 128), 2048);
    for (int tilePx = 16; tilePx <= 256; tilePx *= 2) {
        for (int tiles = 1; tiles <= 2048; ++tiles) {
            const int layers = LimitAtlasReserve(tiles, 2048, tilePx);
            ASSERT_GE(layers, tiles);
            ASSERT_LE(layers, 2048);
            ASSERT_LE((layers - tiles) * tilePx * tilePx * 4, (12 << 20));
        }
    }
    EXPECT_EQ(CustomBlockBudgetMs(true), 40);
    EXPECT_EQ(CustomBlockBudgetMs(false), 2);
}

TEST(AndroidFrameBudget, OptInThermalResponse) {
    perlin::platform::AndroidFrameBudget budget;
    const auto run = [&](int status, int threshold, int frames) {
        int scale = 100;
        while (frames-- > 0)
            scale = budget.Update(true, .01f, 0, 100, status, threshold);
        return scale;
    };
    EXPECT_EQ(run(4, 0, 500), 100);
    EXPECT_EQ(run(-1, 2, 500), 100);
    EXPECT_EQ(run(1, 2, 500), 100);
    EXPECT_EQ(run(2, 2, 500), 85);
    EXPECT_EQ(run(3, 2, 500), 70);
    EXPECT_EQ(run(0, 2, 150), 70);
    EXPECT_EQ(run(0, 2, 1000), 100);
    EXPECT_EQ(budget.Update(false, .01f, 0, 100, 4, 1), 100);
}

TEST(AndroidFrameBudget, ThermalTargetOnlyChangesHotAdaptiveWindows) {
    const auto scale = [](int target, int severity, int limit) {
        perlin::platform::AndroidFrameBudget budget;
        int result = 100;
        for (int i = 0; i < 300; ++i)
            result = budget.Update(true, .025f, limit, 100, severity, 2, target);
        return result;
    };
    EXPECT_EQ(scale(60, 1, 0), 100);
    EXPECT_EQ(scale(30, 2, 0), 85);
    EXPECT_EQ(scale(60, 2, 0), 50);
    EXPECT_EQ(scale(60, 2, 30), 85);
}
