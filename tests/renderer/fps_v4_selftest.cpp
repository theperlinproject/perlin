#include "client/features/worldview/Waterline.hpp"
#include "client/systems/renderer/gpu/terrain/FlatSurface.hpp"
#include "client/systems/renderer/chunk/MeshDemandView.hpp"
#include "client/systems/renderer/gpu/terrain/RecordCompaction.hpp"
#include "client/systems/renderer/gpu/pack/FeedbackPoolPlan.hpp"
#include "util/ReusableObjectPool.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <random>
#include <set>
#include <utility>

using namespace perlin;
using namespace perlin::gpu;

TEST(CameraMedium, WaterlineHysteresis) {
    EXPECT_FALSE(BelowWaterline(0.01f, false));
    EXPECT_TRUE(BelowWaterline(-0.01f, true));
    EXPECT_TRUE(BelowWaterline(0.05f, false));
    EXPECT_FALSE(BelowWaterline(-0.05f, true));
}

TEST(TerrainBlend, FlatWaterRetainsBothSidesNearAndUnderwater) {
    EXPECT_FALSE(SkipUnderside(383 * 383, 65, 63));
    EXPECT_FALSE(SkipUnderside(512 * 512, 62, 63));
    EXPECT_TRUE(SkipUnderside(384 * 384, 65, 63));
}

namespace {
    using Pos = std::pair<int, int>;
    std::set<Pos> Brute(const MeshDemandView& v, const MeshDemandView& old) {
        std::set<Pos> result;
        for (int64_t z = std::max<int64_t>(INT32_MIN, int64_t(v.z) - v.radius - 2);
             z <= std::min<int64_t>(INT32_MAX, int64_t(v.z) + v.radius + 2); ++z)
            for (int64_t x = std::max<int64_t>(INT32_MIN, int64_t(v.x) - v.radius - 2);
                 x <= std::min<int64_t>(INT32_MAX, int64_t(v.x) + v.radius + 2); ++x)
                if (v.Contains(int(x), int(z)) && !old.Contains(int(x), int(z)))
                    result.emplace(x, z);
        return result;
    }
    void Compare(const MeshDemandView& v, const MeshDemandView& old) {
        std::set<Pos> result;
        v.VisitEntering(old, [&](int x, int z) {
            EXPECT_TRUE(result.emplace(x, z).second);
        });
        EXPECT_EQ(result, Brute(v, old));
    }
    struct Entry {
        uint32_t start, size;
    };
    struct Record {
        uint64_t vertex;
        uint32_t bucket, flags;
        bool operator==(const Record&) const = default;
    };
    struct Feedback {
        uint64_t serial;
        int format, source;
    };
    struct Object {
        size_t RetainedBytes() const {
            return 1024;
        }
    };
}
TEST(MeshRequest, WaitsForItsNeighbours) {
    // Waiting for a neighbor should neither duplicate lookups on every frame
    // nor let a partial column skip its own grace period.
    std::mt19937 generator(901);
    for (int run = 0; run < 20000; run++) {
        MeshRequest request;
        const uint64_t now = 10000 + generator() % 3500;
        const bool selfStreaming = generator() % 4 == 0;
        bool ready = true;
        uint64_t key = 1469598103934665603ull;
        for (int i = 0; i < 9; i++) {
            uint64_t version = generator();
            const uint64_t firstSeen = 9000 + generator() % 1001;
            if (i == 4)
                request.Include(version);
            else if (generator() % 4 == 0) {
                version = 0;
                request.Missing(10000);
                ready &= now - 10000 >= 80;
            } else {
                const bool streaming = generator() % 2;
                request.Neighbor(version - 1, streaming, firstSeen);
                ready &= !streaming || now - firstSeen >= 400;
            }
            key = (key ^ version) * 1099511628211ull;
        }
        request.Finish(selfStreaming, 10000);
        EXPECT_EQ(request.key, key);
        EXPECT_EQ(request.Ready(now), (selfStreaming ? now - 10000 > 3000 : ready));
    }
}

TEST(MeshDemandView, MatchesTheReference) {
    std::mt19937 rng(20261202);
    for (int i = 0; i < 1600; ++i) {
        MeshDemandView a{int(rng() % 201) - 100, int(rng() % 201) - 100, int(rng() % 129)};
        MeshDemandView b{a.x + int(rng() % 21) - 10, a.z + int(rng() % 21) - 10, int(rng() % 129)};
        Compare(a, b);
    }
    Compare({INT32_MAX, INT32_MIN, 128}, {INT32_MAX - 8, INT32_MIN + 8, 8});
    Compare({INT32_MIN, INT32_MAX, 32}, {INT32_MIN + 10, INT32_MAX - 10, 16});
    const MeshDemandView high{0, 0, 128}, low{0, 0, 8}, empty{};
    auto pending = Brute(high, empty);
    std::erase_if(pending, [&](const Pos& p) {
        return !low.Contains(p.first, p.second);
    });
    EXPECT_EQ(pending, Brute(low, empty));
    high.VisitEntering(low, [&](int x, int z) {
        pending.emplace(x, z);
    });
    EXPECT_EQ(pending, Brute(high, empty));
}

TEST(RecordCompaction, KeepsEveryRecord) {
    std::mt19937 rng(20261202);
    for (int i = 0; i < 10000; ++i) {
        std::vector<Record> records, expected;
        std::vector<Entry> entries;
        for (int j = 0; j < 1 + int(rng() % 64); ++j) {
            records.resize(records.size() + rng() % 13, {~0ull, ~0u, ~0u});
            const uint32_t n = rng() % 20;
            entries.push_back({uint32_t(records.size()), n});
            for (uint32_t k = 0; k < n; ++k) {
                Record r{uint64_t(rng()), uint32_t(rng()), uint32_t(rng())};
                records.push_back(r);
                expected.push_back(r);
            }
        }
        std::vector<Entry*> order;
        for (auto& e : entries)
            order.push_back(&e);
        std::shuffle(order.begin(), order.end(), rng);
        const auto size = CompactRecordRanges(std::span(order), records);
        EXPECT_EQ(size, expected.size());
        EXPECT_TRUE(std::equal(expected.begin(), expected.end(), records.begin()));
        uint32_t offset = 0;
        for (const auto& e : entries)
            if (e.size) {
                EXPECT_EQ(e.start, offset);
                offset += e.size;
            }
    }
    EXPECT_FALSE(ShouldCompactRecords(400, 10, false));
    EXPECT_TRUE(ShouldCompactRecords(400, 10, true));
    EXPECT_TRUE(ShouldCompactRecords(65536, 20000, false));
    EXPECT_FALSE(ShouldCompactRecords(65536, 50000, false));
}

TEST(FeedbackSlots, OneSlotPerSource) {
    std::mt19937 rng(20261202);
    std::vector<Feedback> slots;
    size_t peak = 0;
    for (uint64_t pass = 1; pass <= 10000; ++pass) {
        std::set<int> sources;
        for (int j = 0; j < 20; ++j) {
            int source = rng() % 32, format = source % 3;
            auto idx = FindFeedbackSlot(
                std::span<const Feedback>(slots), pass,
                [&](const Feedback& f) {
                    return f.format == format;
                },
                [&](const Feedback& f) {
                    return f.source == source;
                });
            if (idx == slots.size())
                slots.push_back({pass, format, source});
            else {
                EXPECT_TRUE(slots[idx].serial != pass || slots[idx].source == source);
                slots[idx] = {pass, format, source};
            }
            sources.insert(source);
            for (int s : sources)
                EXPECT_EQ(std::count_if(slots.begin(), slots.end(),
                                        [&](const Feedback& f) {
                                            return f.serial == pass && f.source == s;
                                        }),
                          1);
        }
        peak = std::max(peak, slots.size());
    }
}

TEST(ReusableObjectPool, CountsOnlyIdleObjects) {
    ReusableObjectPool<Object> pool(16, 16384);
    auto held = pool.Acquire();
    { auto idle = pool.Acquire(); }
    EXPECT_EQ(pool.RetainedBytes(), 1024);
    pool.ClearIdle();
    EXPECT_EQ(pool.RetainedBytes(), 0);
    held.reset();
    EXPECT_EQ(pool.RetainedBytes(), 1024);
    pool.ClearIdle();
    EXPECT_EQ(pool.RetainedBytes(), 0);
}
