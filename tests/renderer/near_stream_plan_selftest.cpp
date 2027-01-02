#include "client/systems/renderer/gpu/terrain/ShadowSlicePlan.hpp"
#include "client/systems/renderer/gpu/terrain/FixedVisibility.hpp"
// NearStreamPlan never skips a near/far terrain stream the cull shader could write.
#include "client/systems/renderer/gpu/terrain/NearStreamPlan.hpp"
#include "client/systems/renderer/gpu/terrain/NearStreamGrid.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainTiles.hpp"

#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

namespace {
    struct Rec {
        float minX, minY, minZ, maxX, maxY, maxZ;
        uint32_t bucket;
        uint32_t flags = 0;
        uint32_t faces[7]{6, 6, 6, 6, 6, 6, 6};
    };
    // terrain_cull.slang reserveCommands, evaluated two ways (plain and fused)
    // to model compiler differences on the GPU.
    bool ShaderNear(const Rec& r, const float c[3], bool fused) {
        const float dx = std::max(std::max(r.minX - c[0], c[0] - r.maxX), 0.0f);
        const float dy = std::max(std::max(r.minY - c[1], c[1] - r.maxY), 0.0f);
        const float dz = std::max(std::max(r.minZ - c[2], c[2] - r.maxZ), 0.0f);
        const float d2 = fused ? std::fma(dz, dz, std::fma(dy, dy, dx * dx)) : dx * dx + dy * dy + dz * dz;
        return d2 <= 1600.0f;
    }
    std::vector<std::pair<int, perlin::gpu::RecordBlock>> Blocks(std::span<const Rec> records) {
        std::vector<std::pair<int, perlin::gpu::RecordBlock>> blocks;
        for (uint32_t i = 0; i < records.size(); ++i)
            blocks.push_back({0, perlin::gpu::SummarizeRecords(records.subspan(i, 1), i)});
        return blocks;
    }
}

TEST(NearStreamPlan, IndirectBoundsTrackCameraAndKeepBorderlineColumns) {
    using namespace perlin::gpu;
    std::vector<Rec> records;
    for (int i = -32; i < 32; ++i) {
        const auto x = float(i * 16);
        records.push_back({x, 0, 0, x + 16, 16, 16, 0});
    }
    const auto span = std::span<const Rec>(records);
    const auto blocks = Blocks(span);
    const auto perColumn = blocks.front().second.runs[0].commands;
    const auto full = 64u * perColumn;
    NearStreamPlan plan;
    plan.Rebuild(blocks, span.size(), 3, 3, 0);
    float planes[6][4] = {{1, 0, 0, -0.0001f}};
    const float camera[3]{};
    plan.Update(span, camera, true, planes, true);
    // The column touching x=0 must be retained for rounding uncertainty.
    EXPECT_EQ(plan.VisibleLimit(0, full), 33u * perColumn);
    EXPECT_EQ(plan.VisibleLimit(0, perColumn), perColumn);
    EXPECT_EQ(plan.VisibleLimit(1, full), full);
    planes[0][3] = -511;
    plan.Update(span, camera, true, planes, true);
    EXPECT_EQ(plan.VisibleLimit(0, full), perColumn);
    plan.Update(span, camera, true, planes, false);
    EXPECT_EQ(plan.VisibleLimit(0, full), full);
    plan.Update(span, camera, true, planes, true);
    plan.BuildUncached(span, blocks, camera, 3, 3, 0, true);
    EXPECT_EQ(plan.VisibleLimit(0, full), full);
}

TEST(NearStreamPlan, CountedDrawsCoverSpanningAndChangingCells) {
    using namespace perlin::gpu;
    std::vector<Rec> records{{-256, 0, 0, -240, 16, 16, 0},
                             {0, 0, 0, 16, 16, 16, 0},
                             {16, 0, 0, 32, 16, 16, 1},
                             {-300, 0, 0, -20, 16, 16, 2}};
    auto blocks = Blocks(records);
    NearStreamGrid<RecordBlock> grid;
    for (auto& entry : blocks)
        grid.Add(entry.second);
    const auto commands = blocks.front().second.runs.front().commands;
    NearStreamPlan plan;
    float planes[6][4]{{1, 0, 0, -32}};
    plan.LimitByCells(grid, planes, 3);
    // Both occupants of the boundary cell are retained, plus the spanning LOD.
    for (uint32_t bucket = 0; bucket < 3; ++bucket)
        EXPECT_EQ(plan.VisibleLimit(bucket, 100), commands);
    grid.Remove(blocks[2].second);
    plan.LimitByCells(grid, planes, 3);
    EXPECT_FALSE(plan.MayDraw(1));
    grid.Add(blocks[2].second);
    planes[0][3] = 300;
    plan.LimitByCells(grid, planes, 3);
    EXPECT_EQ(plan.VisibleLimit(0, 100), 2 * commands);
    EXPECT_EQ(plan.VisibleLimit(1, 100), commands);
    EXPECT_EQ(plan.VisibleLimit(0, 1), 1u);
    plan.Invalidate();
    EXPECT_EQ(plan.VisibleLimit(0, 100), 100u);
}

TEST(NearStreamPlan, NeverSkipsAVisibleRecord) {
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> pos(-200.0f, 200.0f);
    int skippedNear = 0, skippedFar = 0;
    uint64_t advertised = 0, original = 0;
    for (int trial = 0; trial < 300; trial++) {
        const float cam[3] = {pos(rng) + 12345.6f, pos(rng) * 0.2f + 64.0f, pos(rng) - 7654.3f};
        const uint32_t buckets = 3 * 6;
        std::vector<Rec> recs;
        for (int i = 0; i < 400; i++) {
            Rec r;
            // Sections near the 40-block boundary on purpose, plus far ones.
            const float dist = (i % 3 == 0) ? 40.0f + (pos(rng) / 400.0f) : std::fabs(pos(rng));
            const float ang = pos(rng);
            r.minX = std::floor((cam[0] + dist * std::cos(ang)) / 16.0f) * 16.0f;
            r.minZ = std::floor((cam[2] + dist * std::sin(ang)) / 16.0f) * 16.0f;
            r.minY = std::floor((cam[1] + pos(rng) * 0.1f) / 16.0f) * 16.0f;
            r.maxX = r.minX + 16;
            r.maxY = r.minY + 16;
            r.maxZ = r.minZ + 16;
            r.bucket = static_cast<uint32_t>(rng() % buckets);
            for (auto& n : r.faces)
                n = rng() % 3 ? 6 * (rng() % 20000) : 0;
            r.flags = perlin::gpu::TerrainRecordFlags(false, r.faces);
            recs.push_back(r);
        }
        // Group by bucket: only some buckets get records at all.
        for (auto& r : recs)
            if (r.bucket % 3 == 0 && r.bucket / 3 >= 3)
                r.bucket = (r.bucket / 3 % 3) * 3;
        perlin::gpu::NearStreamPlan plan;
        const auto span = std::span<const Rec>(recs);
        const auto build = [&] {
            plan.Rebuild(Blocks(span), span.size(), buckets, 3, 0);
            plan.Update(span, cam, true);
        };
        build();
        for (const Rec& r : recs) {
            if (r.bucket % 3 != 0)
                continue;
            for (bool fused : {false, true}) {
                const bool nearSide = ShaderNear(r, cam, fused);
                EXPECT_FALSE(nearSide && !plan.Near(r.bucket)) << "near stream skipped";
                EXPECT_FALSE(!nearSide && !plan.Far(r.bucket)) << "far stream skipped";
            }
        }
        for (float move : {0.f, 3.99f, 4.25f, -8.f, 60.f}) {
            const float eye[] = {cam[0] + move, cam[1], cam[2]};
            plan.Update(span, eye, true);
            plan.UpdateCommandBounds(span);
            uint32_t full[buckets]{}, close[buckets]{}, distant[buckets]{};
            for (const auto& r : recs) {
                const auto n = perlin::gpu::TerrainRecordCommandBound(r.flags, r.faces);
                full[r.bucket] += n;
                if (ShaderNear(r, eye, true) || ShaderNear(r, eye, false))
                    close[r.bucket] += n;
                if (!ShaderNear(r, eye, true) || !ShaderNear(r, eye, false))
                    distant[r.bucket] += n;
            }
            for (uint32_t b = 0; b < buckets; b += 3) {
                if (!plan.Near(b) || !plan.Far(b))
                    continue;
                const auto a = plan.CommandLimit(b, true, full[b]);
                const auto d = plan.CommandLimit(b, false, full[b]);
                EXPECT_GE(a, close[b]);
                EXPECT_GE(d, distant[b]);
                original += 2 * full[b];
                advertised += a + d;
            }
        }
        plan.Invalidate();
        EXPECT_EQ(plan.CommandLimit(0, true, 9876), 9876);
        build();
        for (uint32_t b = 0; b < buckets; b += 3) {
            skippedNear += !plan.Near(b);
            skippedFar += !plan.Far(b);
        }
    }

    EXPECT_NE(skippedNear, 0);
    EXPECT_LT(advertised, original);
}

TEST(NearStreamPlan, GridCoversBothIndirectStreamsAndCellBoundaries) {
    using namespace perlin::gpu;
    std::vector<Rec> records;
    std::mt19937 random(689);
    for (unsigned i = 0; i < 4500; ++i) {
        const float x = float(int(random() % 65) - 32) * 16, z = float(int(random() % 65) - 32) * 16;
        const float y = float(int(random() % 18) - 9) * 16;
        const float w = i % 15 == 0 ? 256 : 16;
        records.push_back({x, y, z, x + w, y + 16, z + w, 3 * (i % 24)});
    }
    auto blocks = Blocks(records);
    NearStreamGrid<RecordBlock> grid;
    for (auto& [id, b] : blocks)
        grid.Add(b);
    std::span<const Rec> data(records);
    NearStreamPlan cached, original, dirty;
    cached.Rebuild(blocks, records.size(), 72, 3, 0);
    float planes[6][4]{};
    for (int i = 0; i < 400; ++i) {
        float eye[]{float((i / 2) % 9 - 4) * 128, float(i / 2 % 12 - 6) * 16, float(i / 2 % 11 - 5) * 128};
        planes[0][0] = (i % 2) ? 1.f : -1.f;
        planes[0][3] = 1024;
        cached.BuildSpatial(data, grid, eye, 72, 3, 0, planes);
        dirty.BuildSpatial(data, grid, eye, 72, 3, 0);
        original.BuildUncached(data, blocks, eye, 72, 3, 0, true);
        uint32_t full[72]{}, required[2][72]{};
        for (const auto& r : records) {
            auto n = TerrainRecordCommandBound(r.flags, r.faces);
            full[r.bucket] += n;
            for (int j = 0; j < 2; ++j)
                if (ShaderNear(r, eye, true) == bool(j) || ShaderNear(r, eye, false) == bool(j))
                    required[j][r.bucket] += n;
        }
        for (unsigned b = 0; b < 72; b += 3) {
            for (auto plan : {&cached, &dirty}) {
                ASSERT_EQ(plan->Near(b), original.Near(b));
                ASSERT_EQ(plan->Far(b), original.Far(b));
                for (int j = 0; j < 2; ++j)
                    ASSERT_GE(plan->CommandLimit(b, j, full[b]), required[j][b]);
            }
        }
    }
    grid.Clear();
    dirty.BuildSpatial(data, grid, planes[0], 72, 3, 0);
    EXPECT_FALSE(dirty.Near(0));
    EXPECT_FALSE(dirty.Far(0));
}

TEST(NearStreamPlan, TileHolesAndLastLane) {
    std::vector<Rec> records(32, Rec{0, 0, 0, 1, 1, 1, ~0u});
    std::span<const Rec> data(records);
    EXPECT_EQ(perlin::gpu::BuildTerrainTile(data).Live(), 0u);
    records.back().bucket = 0;
    EXPECT_EQ(perlin::gpu::BuildTerrainTile(data).Live(), 0x80000000u);
    EXPECT_EQ(perlin::gpu::BuildTerrainTile(data.first(31)).Live(), 0u);
}

TEST(NearStreamPlan, IncrementalBoundsPreserveTiesAndRecoverAfterInvalidRecords) {
    using namespace perlin::gpu;
    struct {
        size_t count = 0;
        std::array<float, 3> lo{}, hi{};
        bool finite = true;
    } bounds;
    const std::vector<Rec> records{{16, 16, 16, 32, 32, 32, 0},
                                   {0, 0.0f, 0, 16, 16, 16, 0},
                                   {32, -0.0f, 32, 48, 48, 48, 0},
                                   {48, -64, 48, 64, 80, 64, 0},
                                   {64, 0, 64, 80, std::numeric_limits<float>::infinity(), 80, 0}};
    auto blocks = Blocks(records);
    NearStreamGrid<RecordBlock> grid;
    for (size_t i = 0; i < 3; ++i)
        grid.Add(blocks[i].second);
    grid.CopyBounds(0, bounds);
    EXPECT_FALSE(std::signbit(bounds.lo[1]));
    grid.Remove(blocks[0].second);
    grid.CopyBounds(0, bounds);
    EXPECT_TRUE(std::signbit(bounds.lo[1]));
    grid.Add(blocks[3].second);
    grid.CopyBounds(0, bounds);
    EXPECT_EQ(bounds.lo[1], -64);
    EXPECT_EQ(bounds.hi[1], 80);
    grid.Add(blocks[4].second);
    grid.CopyBounds(0, bounds);
    EXPECT_FALSE(bounds.finite);
    grid.Remove(blocks[4].second);
    grid.Remove(blocks[3].second);
    grid.CopyBounds(0, bounds);
    EXPECT_TRUE(bounds.finite);
    EXPECT_EQ(bounds.hi[1], 48);
    grid.Remove(blocks[2].second);
    grid.CopyBounds(0, bounds);
    EXPECT_FALSE(std::signbit(bounds.lo[1]));
    EXPECT_EQ(bounds.hi[1], 16);
    grid.Remove(blocks[1].second);
    grid.CopyBounds(0, bounds);
    EXPECT_EQ(bounds.count, 0u);
}

TEST(NearStreamPlan, SpatialBoundsSurviveSwapRemovalCompactionAndReset) {
    using namespace perlin::gpu;
    std::mt19937 random(551);
    std::vector<Rec> records;
    for (unsigned i = 0; i < 2048; ++i) {
        const float x = float(i % 64) * 16, z = float(i / 64) * 16;
        records.push_back({x, -16, z, x + 16, 32, z + 16, i % 48});
    }
    auto blocks = Blocks(records);
    NearStreamGrid<RecordBlock> grid;
    for (auto& entry : blocks)
        grid.Add(entry.second);
    NearStreamPlan expected, actual;
    for (unsigned i = 0; i < 180; ++i) {
        const auto index = uint32_t(random() % records.size());
        auto& block = blocks[index].second;
        grid.Remove(block);
        auto& r = records[index];
        r.bucket = random() % 60;
        r.minY = float(int(random() % 300) - 150);
        r.maxY = r.minY + 16;
        block = SummarizeRecords(std::span<const Rec>(records).subspan(index, 1), index);
        grid.Add(block);
        if (i % 11 == 0) {
            std::swap(blocks.front().second.start, blocks.back().second.start);
            std::swap(records.front(), records.back());
            grid.Clear();
            blocks = Blocks(records);
            for (auto& entry : blocks)
                grid.Add(entry.second);
        }
        const float eye[] = {float(random() % 1024), 32, float(random() % 512)};
        float planes[6][4]{{1, 0, 0, -eye[0]}, {0, 1, 0, -eye[1]}, {0, 0, -1, eye[2]}};
        expected.Rebuild(blocks, records.size(), 60, 3, 0);
        actual.RebuildSpatial(grid, records.size(), 60, 3, 0);
        EXPECT_FALSE(actual.Matches(records.size(), 60, 3, 0));
        for (auto* plan : {&expected, &actual})
            plan->BuildSpatial(std::span<const Rec>(records), grid, eye, 60, 3, 0, planes);
        for (uint32_t b = 0; b < 60; ++b) {
            ASSERT_EQ(actual.MayDraw(b), expected.MayDraw(b));
            ASSERT_EQ(actual.MayDrawInPlanes(b, planes), expected.MayDrawInPlanes(b, planes));
            ASSERT_EQ(actual.Far(b), expected.Far(b));
            ASSERT_EQ(actual.Near(b), expected.Near(b));
        }
        actual.LimitByCells(grid, planes, 60, true);
        std::array<uint32_t, 60> needed{};
        for (const auto& r : records)
            if (perlin::FrustumVisible(planes, r.minX, r.minY, r.minZ, r.maxX, r.maxY, r.maxZ))
                needed[r.bucket] += TerrainRecordCommandBound(r.flags, r.faces);
        for (uint32_t b = 0; b < needed.size(); ++b) {
            EXPECT_GE(actual.VisibleLimit(b, UINT32_MAX), needed[b]);
            EXPECT_TRUE(!needed[b] || actual.MayDraw(b));
        }
    }
}

TEST(FixedVisibility, PreservesDrawIdsAndKeepsLodAndUncertainBounds) {
    struct Section {
        float minX = -2, minY = 0, minZ = 0, maxX = -1, maxY = 1, maxZ = 1;
        int32_t chunkX = -5, chunkZ = -4;
        uint32_t flags = 0, count = 6;
    };
    std::vector<Section> records(129);
    perlin::gpu::FixedVisibility plan;
    float planes[6][4]{{1, 0, 0, 0}};
    auto prefix = [&](int radius) {
        plan.Build(std::span<const Section>(records));
        return plan.Prefix(129, planes, 0, 0, radius);
    };
    EXPECT_EQ(prefix(0), 0u);
    records[92].maxX = 0;
    EXPECT_EQ(prefix(0), 128u);
    EXPECT_EQ(prefix(5), 0u);
    EXPECT_EQ(prefix(6), 128u);
    records.back().flags = 2;
    records.back().minX = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(prefix(1), 129u);
    records.back().flags |= 1;
    EXPECT_EQ(prefix(1), 0u);
    records[92].count = 0;
    EXPECT_EQ(prefix(0), 0u);
}

TEST(FixedVisibility, PrefixContainsEveryShaderSurvivor) {
    struct Section {
        float minX, minY, minZ, maxX, maxY, maxZ;
        int32_t chunkX, chunkZ;
        uint32_t flags, count;
    };
    std::mt19937 random(37);
    perlin::gpu::FixedVisibility plan;
    std::vector<Section> records;
    for (int trial = 0; trial < 30000; ++trial) {
        const int x = int(random() % 3500000) - 1750000;
        const int z = int(random() % 3500000) - 1750000;
        const int radius = int(random() % 128);
        float planes[6][4]{};
        for (auto& p : planes) {
            for (int j = 0; j < 3; ++j)
                p[j] = float(int(random() % 2001) - 1000) * 0.001f;
            p[3] = -(p[0] * x * 16 + p[2] * z * 16) + float(int(random() % 5000) - 2000);
        }
        records.resize(1 + random() % 400);
        int cx = x, cz = z;
        uint32_t required = 0;
        for (uint32_t i = 0; i < records.size(); ++i) {
            if (i % 64 == 0) {
                cx = x + int(random() % 256) - 128;
                cz = z + int(random() % 256) - 128;
            }
            const int a = cx + int(random() % 8), b = cz + int(random() % 8);
            const float y = float(int(random() % 384) - 64);
            auto& r = records[i];
            r = {float(a * 16), y, float(b * 16), float(a * 16 + 16), y + 16, float(b * 16 + 16),
                 a, b, uint32_t(random() % 300 == 0 ? 2 : random() % 9 == 0), uint32_t(random() % 10)};
            if (!r.count || (r.flags & 1))
                continue;
            const int dx = std::max(0, std::abs(a - x) - 1), dz = std::max(0, std::abs(b - z) - 1);
            if (radius && !(r.flags & 2) && dx * dx + dz * dz >= radius * radius)
                continue;
            bool visible = true;
            for (const auto& p : planes)
                if (p[0] * (p[0] >= 0 ? r.maxX : r.minX) + p[1] * (p[1] >= 0 ? r.maxY : r.minY) +
                        p[2] * (p[2] >= 0 ? r.maxZ : r.minZ) + p[3] < 0)
                    visible = false;
            if (visible)
                required = i + 1;
        }
        plan.Build(std::span<const Section>(records));
        const auto count = static_cast<uint32_t>(records.size());
        const auto prefix = plan.Prefix(count, planes, x, z, radius);
        ASSERT_GE(prefix, required);
        ASSERT_LE(prefix, count);
    }
}

TEST(NearStreamPlan, RefinesMixedCellsWithoutReusingCoarseLimits) {
    using namespace perlin::gpu;
    std::vector<Rec> records{{0, -64, 0, 16, -32, 16, 0}, {0, 16, 0, 16, 32, 16, 1}};
    auto blocks = Blocks(records);
    NearStreamGrid<RecordBlock> grid;
    for (auto& item : blocks)
        grid.Add(item.second);
    NearStreamPlan plan;
    float planes[6][4]{{0, 1, 0, 0}};
    plan.LimitByCells(grid, planes, 2, false);
    EXPECT_TRUE(plan.MayDraw(0));
    plan.LimitByCells(grid, planes, 2, true);
    EXPECT_FALSE(plan.MayDraw(0));
    EXPECT_TRUE(plan.MayDraw(1));
    plan.LimitByCells(grid, planes, 2, false);
    EXPECT_TRUE(plan.MayDraw(0));
}

TEST(NearStreamPlan, SplitStreamsIgnoreOffscreenColumns) {
    using namespace perlin::gpu;
    std::vector<Rec> records{{0, 0, 0, 16, 16, 16, 0}, {64, 0, 0, 80, 16, 16, 0}};
    NearStreamPlan plan;
    plan.Rebuild(Blocks(records), 2, 3, 3, 0);
    const float camera[3]{};
    float planes[6][4]{{1, 0, 0, -48}};
    plan.Update(std::span<const Rec>(records), camera, true, planes, true);
    EXPECT_FALSE(plan.Near(0));
    EXPECT_TRUE(plan.Far(0));
    planes[0][0] = -1;
    planes[0][3] = 32;
    plan.Update(std::span<const Rec>(records), camera, true, planes, true);
    EXPECT_TRUE(plan.Near(0));
    EXPECT_FALSE(plan.Far(0));
}

TEST(ShadowSlices, BoundsFollowHolesPartialRunsAndChangingLight) {
    using namespace perlin::gpu;
    ShadowSlicePlan plan;
    float planes[6][4]{};
    std::vector<Rec> records(11, {0, 0, 0, 16, 16, 16, 0});
    records[10].bucket = 1;
    const auto data = std::span<const Rec>(records);
    std::vector<std::pair<int, RecordBlock>> blocks{{0, SummarizeRecords(data.subspan(1, 5), 1)},
                                                    {1, SummarizeRecords(data.subspan(10), 10)}};
    for (uint32_t parts = 1; parts <= 16; ++parts) {
        plan.Build(blocks, 11, 2, parts);
        for (uint32_t s = 0; s < parts; ++s) {
            const auto first = 11 * s / parts, end = 11 * (s + 1) / parts;
            EXPECT_EQ(plan.Limit(s, 0, planes, 1), uint32_t(first < end && first < 6 && end > 1));
            EXPECT_EQ(plan.Limit(s, 1, planes, 1), uint32_t(first < end && end == 11));
        }
    }
    plan.Build(blocks, 11, 2, 4);
    planes[0][0] = 1;
    planes[0][3] = -17;
    EXPECT_EQ(plan.Limit(3, 1, planes, 10), 0u);
    planes[0][3] = -16;
    EXPECT_GT(plan.Limit(3, 1, planes, 10), 0u);
    plan.Invalidate();
    EXPECT_EQ(plan.Limit(0, 1, planes, 10), 10u);
}
