#include "client/systems/renderer/gpu/terrain/FixedCullPlan.hpp"
#include "client/systems/renderer/gpu/pack/PackBlockCache.hpp"
#include "client/systems/gfx/QuadIndices.hpp"
#include "client/systems/sprites/PackFileLookup.hpp"
#include "client/systems/renderer/gpu/terrain/ArenaMaintenancePolicy.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "util/Rgba.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <random>
#include <thread>

using namespace perlin::gpu;
TEST(StreamingWork, AlignmentAndBatches) {
    for (uint64_t a : {0, 1, 3, 4, 12, 16, 24, 48, 64, 128, 192, 256, 512, 65536}) {
        for (uint64_t v = 0; v < 131073; ++v)
            EXPECT_EQ(upload::AlignUp(v, a), (a ? ((v + a - 1) / a) * a : v));
    }
    constexpr uint64_t mib = 1ull << 20;
    static_assert(upload::InlineLiveBatch(true, true, mib));
    static_assert(!upload::InlineLiveBatch(true, true, 2 * mib));
    static_assert(!upload::InlineLiveBatch(false, true, mib));
    static_assert(!upload::InlineLiveBatch(true, false, mib));
    static_assert(!upload::CopyQueueTakesTextures(true));
    static_assert(upload::CopyQueueTakesTextures(false));
    for (uint64_t limit : {mib / 2, 3 * mib, 16 * mib, 64 * mib}) {
        uint64_t previous = 0;
        unsigned allocations = 0;
        for (uint64_t n = 1; n <= limit; n += 4096) {
            if (n <= previous)
                continue;
            previous = upload::TransferCapacity(n, previous, limit);
            EXPECT_GE(previous, n);
            EXPECT_LE(previous, limit);
            EXPECT_LE(previous - n, 4 * mib);
            ++allocations;
        }
        EXPECT_LE(allocations, 19);
    }
    static_assert(SharedTerrainPatternQuads(20) == 212992);
    static_assert(SharedTerrainPatternQuads(28) <= SharedTerrainPatternQuads(20));
    static_assert(SharedTerrainPatternQuads(0) == 0);
    static_assert(!TerrainPrefetchBudget(false, 512ull << 20, 0));
    static_assert(!TerrainPrefetchBudget(true, 512ull << 20, 600ull << 20));
    static_assert(!TerrainPrefetchBudget(true, 512ull << 20, 430ull << 20));
    static_assert(!TerrainPrefetchBudget(true, 2048ull << 20, 1900ull << 20));
    static_assert(TerrainPrefetchBudget(true, 512ull << 20, 400ull << 20));
    static_assert(SharedTerrainPageBytes(64ull << 20) == (16ull << 20));
    static_assert(SharedTerrainPageBytes(16ull << 20) == (16ull << 20));
    static_assert(PatternCapacity(16384, 262144, false, true) == 262144);
    static_assert(PatternCapacity(16384, 262144, true, true) == 16384);
    static_assert(PatternCapacity(16384, 262144, false, false) == 32768);
    static_assert(PatternCapacity(400000, 500000, false, true) == 500000);
    static_assert(PatternCapacity(400000, 800000, false, false) == 800000);
    static_assert(PatternCapacity(400000, 800000, true, false) == 400000);
    static_assert(PatternCapacity(262144, 699392, false, false) == 524288);
    static_assert(PatternCapacity(16384, 1000000, false, true) * 24 <= (8ull << 20));
}

TEST(StreamingWork, PackLookupKeepsItsRoots) {
    // A second reader must see the same priority order, including late local folders.
    perlin::ServerPacks registry;
    perlin::ServerPacks::LookupSnapshot roots;
    registry.RefreshLookup(roots);
    EXPECT_TRUE(roots.roots.empty());
    registry.AddDirectory("low");
    registry.RefreshLookup(roots);
    ASSERT_EQ(roots.roots.size(), 1);
    EXPECT_FALSE(roots.roots.front().extracted);
    const auto* stable = roots.roots.data();
    registry.RefreshLookup(roots);
    EXPECT_EQ(stable, roots.roots.data());
    registry.AddDirectory("high");
    registry.RefreshLookup(roots);
    ASSERT_EQ(roots.roots.size(), 2);
    EXPECT_EQ(roots.roots.back().path, "high");
    EXPECT_FALSE(roots.roots.back().extracted);
    EXPECT_EQ(roots.version, registry.Generation());

    // Partially transparent and unaligned glyph rows, empty spans and incomplete tails.
    for (size_t pixels = 0; pixels < 260; ++pixels) {
        std::vector<uint8_t> input(2 + 4 * pixels, 0), expected = input;
        for (size_t i = 0; i < pixels; ++i) {
            if (i >= 32 && i < 64)
                continue;
            const size_t at = 1 + 4 * i;
            const unsigned alpha = i % 256;
            expected[at + 3] = input[at + 3] = static_cast<uint8_t>(alpha);
            for (unsigned c = 0; c < 3; ++c) {
                input[at + c] = static_cast<uint8_t>(255 - 31 * c);
                expected[at + c] = static_cast<uint8_t>((input[at + c] * alpha + 127) / 255);
            }
        }
        auto out = input;
        std::fill(out.begin() + 1, out.end() - 1, 123);
        perlin::rgba::PremultiplyRgba(out.data() + 1, input.data() + 1, pixels);
        EXPECT_EQ(out, expected);
        perlin::rgba::PremultiplyRgba(input.data() + 1, input.data() + 1, pixels);
        EXPECT_EQ(input, expected);
    }
}

TEST(StreamingWork, InkBandsCoverEveryPixelOnce) {
    constexpr size_t stride = 64, rowBytes = 40;
    for (int height : {1, 15, 16, 17, 100}) {
        for (int inked = -1; inked < height; ++inked) {
            std::vector<uint8_t> region(stride * static_cast<size_t>(height), 0);
            for (int row : {inked, height - 1})
                if (inked >= 0)
                    region[static_cast<size_t>(row) * stride + rowBytes - 1] = 7;
            // Pixels beside the region do not count.
            region[rowBytes] = 9;
            int next = 0, rows = 0;
            perlin::rgba::ForEachInkBand(region.data(), stride, rowBytes, height, [&](int first, int count) {
                EXPECT_GE(first, next);
                EXPECT_GT(count, 0);
                next = first + count;
                for (int row : {inked, height - 1})
                    rows += row >= first && row < next;
            });
            EXPECT_LE(next, height);
            EXPECT_EQ(rows, inked < 0 ? 0 : 2);
        }
    }
}

TEST(StreamingWork, PackBlockCacheIsShared) {
    PackBlockCache palette;
    palette.Reset();
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < 4; ++i)
        workers.emplace_back([&] {
            for (unsigned index = 0; index < 65536; ++index) {
                auto p = palette.Get(static_cast<uint16_t>(index), [&] {
                    return PackBlock{int(index >> 1) - 1, bool(index & 1)};
                });
                EXPECT_EQ(p.id, std::min(int(index >> 1) - 1, 32000));
                EXPECT_EQ(p.fluid, bool(index & 1));
            }
        });
    for (auto& worker : workers)
        worker.join();
    auto p = palette.Get(65535, [] {
        ADD_FAILURE();
        return PackBlock{};
    });
    EXPECT_EQ(p.id, 32000);
    EXPECT_TRUE(p.fluid);
    palette.Reset();
    EXPECT_EQ(palette
                  .Get(65535,
                       [] {
                           return PackBlock{12, false};
                       })
                  .id,
              12);
}

TEST(StreamingWork, QuadIndicesInParts) {
    std::mt19937 rng(421);
    std::vector<uint32_t> actual(6 * 200000), expected(actual.size());
    perlin::WriteQuadIndices(expected.data(), 0, 200000);
    for (uint32_t first = 0; first < 200000;) {
        uint32_t end = std::min<uint32_t>(200000, first + 1 + rng() % 8192);
        perlin::WriteQuadSuffix(actual.data() + 6 * first, first, end);
        first = end;
    }
    EXPECT_EQ(actual, expected);
}

TEST(StreamingWork, CullColumnsAreOrdered) {
    std::mt19937 rng(421);
    struct Chunk {
        int page;
        uint32_t vOff;
        int cx = 0, cz = 0, size = 16;
    };
    std::vector<std::pair<int, Chunk>> chunks, lods;
    std::vector<CullColumn<Chunk>> columns;
    for (int i = 0; i < 2000; ++i)
        (i % 5 ? chunks : lods).push_back({i, {int(rng() % 16), uint32_t(i) * 4}});
    OrderCullColumns(chunks, lods, columns);
    ASSERT_EQ(columns.size(), 2000);
    for (size_t i = 1; i < columns.size(); ++i) {
        const auto& a = columns[i - 1];
        const auto& b = columns[i];
        EXPECT_TRUE(a.page < b.page || (a.page == b.page && a.chunk->vOff < b.chunk->vOff));
        EXPECT_EQ(b.lod, ((b.chunk->vOff / 4) % 5 == 0));
    }
    std::vector<CullColumn<Chunk>> some;
    OrderCullColumns(chunks, lods, some, [](uint32_t page) {
        return page % 3 == 0;
    });
    std::erase_if(columns, [](const auto& column) {
        return column.page % 3 != 0;
    });
    ASSERT_EQ(some.size(), columns.size());
    for (size_t i = 0; i < some.size(); ++i)
        EXPECT_EQ(some[i].chunk, columns[i].chunk);
}

TEST(StreamingWork, CullColumnsStartAtTheCamera) {
    std::mt19937 rng(421);
    struct Chunk {
        int page;
        uint32_t vOff;
        int cx, cz, size;
    };
    std::vector<std::pair<int, Chunk>> chunks, lods;
    std::vector<CullColumn<Chunk>> columns;
    for (int i = 0; i < 2000; ++i)
        chunks.push_back(
            {i, {int(rng() % 16), uint32_t(i) * 4, int(rng() % 64) - 32, int(rng() % 64) - 32, 16}});
    lods.push_back({0, {3, 8000, 5, -5, 32}});
    CullOrigin origin;
    ASSERT_TRUE(origin.Follow(-9, 7));
    OrderCullColumns(
        chunks, lods, columns,
        [](uint32_t) {
            return true;
        },
        &origin);
    ASSERT_EQ(columns.size(), 2001);
    const auto distance = [](const Chunk& c) {
        const double half = c.size / 2.0;
        return std::hypot(c.cx * c.size + half - (-9 * 16 + 8), c.cz * c.size + half - (7 * 16 + 8));
    };
    std::vector<uint32_t> pages;
    for (size_t i = 0; i < columns.size(); ++i) {
        const auto& column = columns[i];
        if (i && columns[i - 1].page == column.page) {
            EXPECT_LE(distance(*columns[i - 1].chunk), distance(*column.chunk));
            continue;
        }
        EXPECT_FALSE(std::ranges::contains(pages, column.page)) << "a page is one draw";
        pages.push_back(column.page);
    }
    EXPECT_TRUE(std::ranges::is_sorted(pages));
}

TEST(StreamingWork, CullOriginFollowsInSteps) {
    CullOrigin origin;
    EXPECT_FALSE(origin.Follow(1, -1));
    EXPECT_TRUE(origin.Follow(2, 0));
    EXPECT_FALSE(origin.Follow(1, 1));
    EXPECT_TRUE(origin.Follow(0, 0));
}

TEST(StreamingWork, CullWritesMatchTheReference) {
    std::mt19937 rng(421);
    std::vector<uint32_t> previous, next, gpu;
    FixedCullWrites plan;
    for (int step = 0; step < 3000; ++step) {
        next = previous;
        if (step % 5 == 0)
            next.resize(rng() % 16000);
        for (int i = 0; i < step % 30 && !next.empty(); ++i)
            next[rng() % next.size()] = rng();
        bool reset = step % 17 == 0;
        if (reset)
            gpu.clear();
        plan.Plan(previous, next, reset);
        gpu.resize(next.size());
        EXPECT_LE(plan.count, 8);
        for (size_t i = 0; i < plan.count; ++i) {
            auto r = plan.ranges[i];
            EXPECT_LE(r.end, next.size());
            EXPECT_LT(r.first, r.end);
            std::copy(next.begin() + r.first, next.begin() + r.end, gpu.begin() + r.first);
        }
        EXPECT_EQ(gpu, next);
        previous.swap(next);
    }
}

TEST(StreamingWork, PackFileLookup) {
    namespace fs = std::filesystem;
    auto dir = fs::temp_directory_path() / ("perlin-lookup-" + std::to_string(std::random_device{}()));
    EXPECT_TRUE(fs::create_directory(dir));
    std::ofstream(dir / "Foo.png") << "test";
    perlin::ui::PackFileLookup files;
    EXPECT_TRUE(files.MayExist(1, dir.string(), "foo.PNG"));
    EXPECT_FALSE(files.MayExist(1, dir.string(), "absent.png"));
    EXPECT_FALSE(files.MayExist(1, dir.string(), "missing/asset.png"));
    std::ofstream(dir / "absent.png") << "test";
    EXPECT_TRUE(files.MayExist(2, dir.string(), "absent.png"));
    fs::remove_all(dir);
}
