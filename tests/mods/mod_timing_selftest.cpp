#include "client/features/mods/ModTiming.hpp"

#include <gtest/gtest.h>
#include <chrono>
#include <cstdint>
#include <limits>

TEST(ModTiming, OverridesExpire) {
    using namespace std::chrono_literals;
    using perlin::mods::OverrideExpiry;
    using Clock = std::chrono::steady_clock;

    constexpr Clock::time_point start = Clock::time_point{} + 37s;
    static_assert(OverrideExpiry(start, std::numeric_limits<int32_t>::min()) == start + 50ms);
    static_assert(OverrideExpiry(start, 0) == start + 50ms);
    static_assert(OverrideExpiry(start, 1) == start + 50ms);
    static_assert(OverrideExpiry(start, 200) == start + 10s);
    static_assert(OverrideExpiry(start, std::numeric_limits<int32_t>::max()) == start + 10s);

    for (int32_t ticks = 1; ticks <= 200; ++ticks) {
        const auto expiry = OverrideExpiry(start, ticks);
        const auto expected = start + std::chrono::milliseconds(50 * ticks);
        ASSERT_EQ(expiry, expected) << "Unexpected host deadline for " << ticks << " ticks";
        ASSERT_EQ(OverrideExpiry(start + 1s, ticks), expected + 1s)
            << "Unexpected host deadline for " << ticks;
    }
}

TEST(ModTiming, OverridesOutliveAPause) {
    using namespace std::chrono_literals;
    using perlin::mods::OverrideExpiry;
    const auto start = std::chrono::steady_clock::time_point{} + 1h;
    perlin::mods::OverrideClock clock;

    const auto expiry = OverrideExpiry(clock.Now(start), 10);
    clock.SetPaused(true, start + 100ms);
    clock.SetPaused(true, start + 20s);
    EXPECT_LT(clock.Now(start + 60s), expiry);

    clock.SetPaused(false, start + 60s);
    EXPECT_LT(clock.Now(start + 60s + 399ms), expiry);
    EXPECT_GE(clock.Now(start + 60s + 400ms), expiry);

    clock.SetPaused(true, start + 61s);
    clock.SetPaused(false, start + 71s);
    EXPECT_EQ(clock.Now(start + 80s), start + 80s - 59900ms - 10s);
}

TEST(ModTiming, AnExportFollowsItsFrames) {
    using namespace std::chrono_literals;
    const auto start = std::chrono::steady_clock::time_point{} + 1h;
    perlin::mods::OverrideClock clock;
    clock.Step(1s);
    EXPECT_EQ(clock.Now(start), start) << "only a held clock is stepped";

    clock.SetPaused(true, start);
    for (int i = 0; i < 3; ++i)
        clock.Step(16ms);
    EXPECT_EQ(clock.Now(start + 20s), start + 48ms);

    clock.SetPaused(false, start + 20s);
    EXPECT_EQ(clock.Now(start + 21s), start + 1048ms);
}
