#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/diagnostics/FrameBound.hpp"
#include "client/systems/diagnostics/FrameSummary.hpp"

#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <thread>

using perlin::frame::FrameSummary;

namespace {
    constexpr const char* kStages[] = {"session", "entities", "present", "hud"};
    using Own = std::array<double, 4>;

    FrameSummary Warm() {
        FrameSummary summary{kStages};
        for (int i = 0; i < 100; ++i)
            EXPECT_FALSE(summary.Add(2.0, Own{0.5, 0.25, 1.0, 0.0}));
        return summary;
    }
}

TEST(FrameSummary, TellsTheAverageFrame) {
    auto summary = Warm();
    EXPECT_EQ(summary.Take(), "no slow frame; average present 1.00, session 0.50, entities 0.25, other 0.25");
    EXPECT_EQ(summary.Take(), "no frames");
}

TEST(FrameSummary, ExplainsSlowFrames) {
    auto summary = Warm();
    const auto line = summary.Add(50.0, Own{40.0, 0.5, 4.0, 0.0}, {"player_list", 35.0});
    ASSERT_TRUE(line);
    EXPECT_EQ(*line, "50.0 ms, usually 2.0: session 40.0, present 4.0, other 6.0; longest player_list 35.0");
    EXPECT_TRUE(summary.Take().starts_with("1 slow frame, the worst 50.0 ms; average "));

    // Not slow enough for a line of its own, so the summary explains it.
    EXPECT_FALSE(summary.Add(20.0, Own{0.0, 18.0, 0.0, 0.0}, {"text", 1.0}));
    EXPECT_TRUE(summary.Take().starts_with("1 slow frame, the worst 20.0 ms, usually 2."));
}

TEST(FrameSummary, SlowFramesTellWhatTheyWaitedFor) {
    auto summary = Warm();
    const auto line = summary.Add(50.0, Own{40.0, 0.5, 4.0, 0.0}, {}, "the driver had 3 new pipelines");
    ASSERT_TRUE(line);
    EXPECT_TRUE(line->ends_with("other 6.0; the driver had 3 new pipelines")) << *line;
}

TEST(FrameSummary, StaysShortInABadHour) {
    auto summary = Warm();
    int lines = 0;
    for (int i = 0; i < 1000; ++i) {
        lines += summary.Add(90.0 + i, Own{80.0, 0.0, 0.0, 0.0}).has_value();
        for (int calm = 0; calm < 100; ++calm)
            summary.Add(2.0, Own{});
    }
    EXPECT_EQ(lines, 2);
    const std::string text = summary.Take();
    EXPECT_TRUE(text.starts_with("1000 slow frames, the worst 1089.0 ms, usually 2.")) << text;
    EXPECT_LT(text.size(), 300u);
}

TEST(FrameSummary, StagesCountWithoutTheOnesInside) {
    using namespace perlin::frame;
    auto& profiler = Profiler::Get();
    const auto sleep = [] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    };
    (void)profiler.FinishFrame(std::chrono::steady_clock::now()); // recording starts with the next frame
    (void)profiler.Summary().Take();
    const auto start = std::chrono::steady_clock::now();
    {
        ProfileScope outer(Profiler::Entities);
        ProfileScope inner(Profiler::EntityPoses);
        sleep();
    }
    std::thread([&] {
        ProfileScope elsewhere(Profiler::Hud);
        sleep();
    }).join();
    (void)profiler.FinishFrame(start);
    const std::string text = profiler.Summary().Take();
    EXPECT_NE(text.find("entity poses"), std::string::npos) << text;
    EXPECT_EQ(text.find("entities"), std::string::npos) << text;
    EXPECT_EQ(text.find("hud"), std::string::npos) << "only the thread that draws counts: " << text;
    EXPECT_NE(text.find("other"), std::string::npos) << text;
}

TEST(FrameBound, NamesWhatTheFrameWaitsFor) {
    using perlin::diagnostics::FrameBound;
    EXPECT_STREQ(FrameBound({.frame = 8.4, .cpu = 2, .gpu = 5, .shortest = 8.33}), "fps limit");
    EXPECT_STREQ(FrameBound({.frame = 12.6, .cpu = 5.3, .shortest = 3.47}), "unknown")
        << "far slower than the limit, and nothing explains it";
    EXPECT_STREQ(FrameBound({.frame = 12.6, .cpu = 3, .gpu = 11.9, .driver = 4, .shortest = 3.47}), "gpu");
    EXPECT_STREQ(FrameBound({.frame = 12.6, .cpu = 3, .gpu = 5, .driver = 11}), "driver");
    EXPECT_STREQ(FrameBound({.frame = 12.6, .cpu = 12, .gpu = 5, .driver = 6}), "cpu");
}
