#include "client/systems/renderer/gpu/terrain/RegionMasks.hpp"
#include "client/systems/gfx/FrustumPlanes.hpp"
#include "client/systems/gfx/QuadIndices.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <utility>
#include <vector>

using namespace perlin;
namespace {
    using Clock = std::chrono::steady_clock;
    struct Box {
        float x0, y0, z0, x1, y1, z1;
    };
}
namespace {
    constexpr int outsideBox = -1;
    constexpr int insideBox = 0;
    constexpr int intersectingBox = 1;
}

namespace {
    // Exact original Frustum::Test, including unordered plane handling.
    int OriginalTest(const float (&planes)[6][4], const Box& b) {
        int result = insideBox;
        for (const auto& p : planes) {
            const float maxDistance = p[0] * (p[0] >= 0 ? b.x1 : b.x0) + p[1] * (p[1] >= 0 ? b.y1 : b.y0) +
                                      p[2] * (p[2] >= 0 ? b.z1 : b.z0) + p[3];
            if (maxDistance < 0)
                return outsideBox;
            const float minDistance = p[0] * (p[0] >= 0 ? b.x0 : b.x1) + p[1] * (p[1] >= 0 ? b.y0 : b.y1) +
                                      p[2] * (p[2] >= 0 ? b.z0 : b.z1) + p[3];
            if (minDistance < 0)
                result = intersectingBox;
        }
        return result;
    }
    void Compare(const float (&planes)[6][4], const Box& parent, const Box& section) {
        const int reference = OriginalTest(planes, parent);
        const unsigned mask =
            FrustumPlaneMask(planes, parent.x0, parent.y0, parent.z0, parent.x1, parent.y1, parent.z1);
        EXPECT_EQ((reference == outsideBox), (mask == kFrustumOutside));
        EXPECT_EQ((reference == insideBox), (mask == 0));
        if (reference == outsideBox)
            return;
        const bool expected =
            reference == insideBox ||
            FrustumVisible(planes, section.x0, section.y0, section.z0, section.x1, section.y1, section.z1);
        const bool actual = FrustumSectionVisible(planes, mask, parent.x0, parent.y0, parent.y1, parent.z0,
                                                  section.y0, section.y1, parent.x1, parent.z1);
        EXPECT_EQ(expected, actual);
    }
}
TEST(RenderHotpath, SectionsMatchTheirParent) {
    std::mt19937 rng(387367);
    for (int i = 0; i < 150000; ++i) {
        const float scale = i % 17 == 0 ? 32768.0f : 1.0f;
        const float x = float(int(rng() % 1600) - 800) * scale, z = float(int(rng() % 1600) - 800) * scale;
        const float y = float(int(rng() % 160) - 64), height = float(1 + rng() % 320);
        const Box parent{x, y, z, x + 16, y + height, z + 16};
        float planes[6][4];
        for (auto& plane : planes) {
            for (int k = 0; k < 3; ++k)
                plane[k] = float(int(rng() % 65) - 32) / 32;
            // Move planes around the box, producing plenty of partially visible parents.
            const float dx = (parent.x0 + parent.x1) * .5f, dy = (parent.y0 + parent.y1) * .5f,
                        dz = (parent.z0 + parent.z1) * .5f;
            plane[3] = -(plane[0] * dx + plane[1] * dy + plane[2] * dz) + float(int(rng() % 400) - 100);
        }
        if (i % 13 == 0)
            planes[0][1] = std::numeric_limits<float>::quiet_NaN();
        if (i % 19 == 0) {
            planes[1][0] = 0;
            planes[1][1] = 0;
            planes[1][2] = 0;
            planes[1][3] = 0;
        }
        const FrustumMaskBatch batch(planes);
        EXPECT_EQ(batch.Mask(x, y, z, x + 16, y + height, z + 16),
                  FrustumPlaneMask(planes, x, y, z, x + 16, y + height, z + 16));
        for (int sy = 0; sy < 12; ++sy) {
            // Real chunk section bounds may protrude beyond minY and maxY.
            const float lo = y - 16 + height * float(sy) / 10;
            Compare(planes, parent, {x, lo, z, x + 16, lo + 16, z + 16});
        }
    }
}

TEST(RenderHotpath, BatchKeepsUnorderedPlanesOnlyWhenAnotherPlaneIntersects) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float planes[6][4]{{nan, 0, 0, 0}, {0, 1, 0, 0}, {}, {}, {0, 0, 1, 0}, {nan, 0, 0, 0}};
    const FrustumMaskBatch batch(planes);
    EXPECT_EQ(batch.Mask(0, 0, 0, 1, 1, 1), 0);
    EXPECT_EQ(batch.Mask(0, -1, 0, 1, 0, 1), 0x23);
    EXPECT_EQ(batch.Mask(0, 0, -1, 1, 1, 0), 0x31);
    EXPECT_EQ(batch.Mask(0, -2, 0, 1, -1, 1), kFrustumOutside);
    EXPECT_EQ(batch.Mask(0, -1, -2, 1, 1, -1), kFrustumOutside);
}

TEST(RenderHotpath, SquaresOfColumnsDecideLikeTheColumns) {
    std::mt19937 rng(8171);
    gpu::RegionMasks regions;
    size_t decided = 0, asked = 0;
    for (int view = 0; view < 60; ++view) {
        const int cx = int(rng() % 4000) - 2000, cz = int(rng() % 4000) - 2000, radius = 2 + int(rng() % 60);
        const float turn = float(rng() % 6283) / 1000.0f, half = 0.9f;
        const float camX = cx * 16.0f + 5, camY = 80, camZ = cz * 16.0f + 9;
        float planes[6][4]{};
        const auto through = [&](int i, float nx, float ny, float nz, float back) {
            planes[i][0] = nx;
            planes[i][1] = ny;
            planes[i][2] = nz;
            planes[i][3] = back - (nx * camX + ny * camY + nz * camZ);
        };
        through(0, std::cos(turn - half), 0, std::sin(turn - half), 0);
        through(1, std::cos(turn + half), 0, std::sin(turn + half), 0);
        through(2, std::cos(turn) * .5f, .85f, std::sin(turn) * .5f, 0);
        through(3, std::cos(turn) * .5f, -.85f, std::sin(turn) * .5f, 0);
        through(4, std::cos(turn), 0, std::sin(turn), 0);
        through(5, -std::cos(turn), 0, -std::sin(turn), 900);
        const FrustumMaskBatch batch(planes);
        regions.Build(batch, cx, cz, radius, -64, 320);
        for (int x = cx - radius - 12; x <= cx + radius + 12; ++x)
            for (int z = cz - radius - 12; z <= cz + radius + 12; ++z) {
                const float lo = -64 + float(rng() % 100), hi = 320 - float(rng() % 200);
                const bool inRange = InJavaViewDistance(cx, cz, x, z, radius);
                const uint8_t mask = batch.Mask(x * 16.0f, lo, z * 16.0f, x * 16.0f + 16, hi, z * 16.0f + 16);
                const auto kind = regions.Of(x, z);
                if (kind == gpu::RegionMasks::Kind::Outside)
                    ASSERT_TRUE(!inRange || mask == kFrustumOutside) << x << "," << z;
                if (kind == gpu::RegionMasks::Kind::Inside)
                    ASSERT_TRUE(inRange && mask == 0) << x << "," << z;
                decided += inRange && kind != gpu::RegionMasks::Kind::Test;
                asked += inRange;
            }
    }
    EXPECT_GT(decided * 2, asked) << "most columns need no test of their own";
}

TEST(RenderHotpath, QuadIndices) {
    std::vector<uint32_t> reference, incremental;
    std::mt19937 rng(19);
    for (uint32_t q = 0; q < 100000; ++q) {
        for (uint32_t offset : {0u, 1u, 2u, 0u, 2u, 3u})
            reference.push_back(q * 4 + offset);
    }
    std::vector<uint8_t> unaligned(reference.size() * sizeof(uint32_t) + 1);
    WriteQuadIndices(unaligned.data() + 1, 0, 100000);
    EXPECT_EQ(std::memcmp(unaligned.data() + 1, reference.data(), reference.size() * sizeof(uint32_t)), 0);
    for (int i = 0; i < 500; ++i) {
        const uint32_t quads = 1 + rng() % 100000;
        GrowQuadIndices(incremental, quads * 6);
        ASSERT_GE(incremental.size(), quads * 6);
        EXPECT_TRUE(std::equal(reference.begin(), reference.begin() + quads * 6, incremental.begin()));
    }
}

TEST(RenderHotpath, VisibleSectionCount) {
    // Six inward-facing planes, a tilted view volume, full-height columns,
    // and boxes at the edges.
    const float p[6][4] = {{1, 0, 0, 500},    {-1, 0, 0, 500},  {0, 1, .1f, 25},
                           {0, -1, .1f, 160}, {.5f, 0, 1, 400}, {-.5f, 0, -1, 400}};
    std::vector<Box> boxes;
    for (int x = -640; x < 640; x += 16)
        for (int z = -640; z < 640; z += 16)
            boxes.push_back({float(x), -60, float(z), float(x + 16), 300, float(z + 16)});
    const auto count = [&](bool masked) {
        uint64_t visible = 0;
        for (const auto& b : boxes) {
            if (masked) {
                const unsigned mask = FrustumPlaneMask(p, b.x0, b.y0, b.z0, b.x1, b.y1, b.z1);
                if (mask == kFrustumOutside)
                    continue;
                for (int y = -64; y < 320; y += 16)
                    visible += FrustumSectionVisible(p, mask, b.x0, b.y0, b.y1, b.z0, float(y), float(y + 16),
                                                     b.x1, b.z1);
            } else {
                const int state = OriginalTest(p, b);
                if (state == outsideBox)
                    continue;
                for (int y = -64; y < 320; y += 16)
                    visible += state == insideBox ||
                               FrustumVisible(p, b.x0, float(y), b.z0, b.x1, float(y + 16), b.z1);
            }
        }
        return visible;
    };
    EXPECT_EQ(count(true), count(false));
}
