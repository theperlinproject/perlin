// RecordOrder holds every record once and puts near ones first.
#include "client/systems/renderer/gpu/terrain/RecordOrder.hpp"

#include <gtest/gtest.h>
#include <random>
#include <vector>

namespace {
    struct Rec {
        float minX, minY, minZ, maxX, maxY, maxZ;
        uint32_t bucket;
    };
    std::vector<Rec> Scattered(size_t count) {
        std::mt19937 random(4711);
        std::uniform_int_distribution<int> chunk(-20, 20), section(-4, 19);
        std::vector<Rec> records;
        for (size_t i = 0; i < count; ++i) {
            const float x = chunk(random) * 16.0f, y = section(random) * 16.0f, z = chunk(random) * 16.0f;
            records.push_back({x, y, z, x + 16, y + 16, z + 16, i % 9 ? 0u : ~0u});
        }
        return records;
    }
    float Distance(const Rec& r, const float (&c)[3]) {
        const float dx = std::max({r.minX - c[0], c[0] - r.maxX, 0.0f});
        const float dy = std::max({r.minY - c[1], c[1] - r.maxY, 0.0f});
        const float dz = std::max({r.minZ - c[2], c[2] - r.maxZ, 0.0f});
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    void ExpectEveryIndexOnce(std::span<const uint32_t> order, size_t count) {
        std::vector<bool> seen(count);
        ASSERT_EQ(order.size(), count);
        for (const uint32_t i : order) {
            ASSERT_LT(i, count);
            EXPECT_FALSE(seen[i]);
            seen[i] = true;
        }
    }
}

TEST(RecordOrder, PutsNearRecordsFirstAndEmptyOnesLast) {
    const auto records = Scattered(3000);
    const float camera[3] = {37.5f, 70.0f, -90.25f};
    perlin::gpu::RecordOrder order;
    EXPECT_EQ(order.Update(std::span<const Rec>(records), camera, false), 0u);
    ExpectEveryIndexOnce(order.Indices(), records.size());
    float furthest = 0.0f;
    bool empty = false;
    for (const uint32_t i : order.Indices()) {
        if (records[i].bucket == ~0u) {
            empty = true;
            continue;
        }
        EXPECT_FALSE(empty);
        const float distance = Distance(records[i], camera);
        EXPECT_GT(distance, furthest - 4.01f);
        furthest = std::max(furthest, distance);
    }
}

TEST(RecordOrder, SortsAgainOnlyWhenItHelps) {
    auto records = Scattered(1000);
    const float camera[3] = {8.0f, 70.0f, 8.0f};
    const float beside[3] = {9.0f, 71.0f, 7.0f};
    const float away[3] = {40.0f, 70.0f, 8.0f};
    perlin::gpu::RecordOrder order;
    order.Update(std::span<const Rec>(records), camera, false);
    EXPECT_EQ(order.Update(std::span<const Rec>(records), beside, false), records.size());
    EXPECT_EQ(order.Update(std::span<const Rec>(records), away, false), 0u);

    // New records join at the end, and a later sort moves them to their place.
    const size_t before = records.size();
    const auto more = Scattered(200);
    records.insert(records.end(), more.begin(), more.end());
    EXPECT_EQ(order.Update(std::span<const Rec>(records), away, true), before);
    ExpectEveryIndexOnce(order.Indices(), records.size());
    size_t sorts = 0;
    for (uint32_t frame = 0; frame < 2 * perlin::gpu::RecordOrder::kQuietFrames; ++frame)
        sorts += order.Update(std::span<const Rec>(records), away, false) == 0;
    EXPECT_EQ(sorts, 1u);

    records.resize(300);
    EXPECT_EQ(order.Update(std::span<const Rec>(records), away, true), 0u);
    ExpectEveryIndexOnce(order.Indices(), records.size());
}
