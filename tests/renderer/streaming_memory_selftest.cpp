#include "client/systems/renderer/StreamingMemory.hpp"
#include <gtest/gtest.h>

TEST(StreamingMemory, AdaptsToPressure) {
    using perlin::StreamingMemory;
    constexpr uint64_t mib = 1ull << 20, total = 16384 * mib;
    static_assert(StreamingMemory::Budget(total) == 4096 * mib);
    StreamingMemory guard;
    for (int i = 0; i < 120; ++i)
        guard.Sample(128, 20000, 2600 * mib, total, false);
    ASSERT_TRUE(guard.limit == 128);
    for (int i = 0; i < 2; ++i)
        guard.Sample(128, 20409, 8311 * mib, total, false);
    ASSERT_TRUE(guard.limit == 128);
    guard.Sample(128, 20409, 8311 * mib, total, false);
    const int reduced = guard.limit;
    ASSERT_TRUE(reduced == 80);
    for (int i = 0; i < 12; ++i)
        guard.Sample(128, 20409, 8311 * mib, total, true);
    ASSERT_TRUE(guard.limit == reduced);
    for (int i = 0; i < 45; ++i)
        guard.Sample(128, 12000, 2200 * mib, total, false);
    ASSERT_TRUE(guard.limit == reduced + 2);
    guard = {};
    for (int i = 0; i < 3; ++i)
        guard.Sample(64, 8000, 500 * mib, total, true);
    ASSERT_TRUE(guard.limit < 64);
    guard = {};
    for (int i = 0; i < 120; ++i)
        guard.Sample(8, 300, 9000 * mib, total, true);
    ASSERT_TRUE(guard.limit == 128);
}
